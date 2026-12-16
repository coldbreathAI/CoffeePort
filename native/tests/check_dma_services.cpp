// Host substitutes only the GPU backend, command transport and guest scheduler.
#include "gx2/generic_display.h"
#include "gx2/generic_surfaces.h"
#include "gx2/generic_dma.h"
#include <cassert>
#include <thread>
#ifndef _WIN32
#include <sys/mman.h>
#endif

constexpr uint32_t base = mem::kMem2Start, size = 8u << 20;
constexpr uint32_t sem = base + 64, src = base + 128, dst = base + 256;
constexpr uint64_t start = 0x12345678efffffffull;
static uint32_t bump = base + 4096;
static std::atomic_uint errors{}, blocked{}, idle{}, flushed{};
static std::vector<gx2::resources::Range> invalidated;
void log_msg(const char*, ...) { ++errors; }
uint64_t timebase::guest_now() { return start; } // distinct tickets at the same tick
void threads::block_begin() { ++blocked; }
void threads::block_end() { --blocked; }
uint32_t mem_default_alloc(uint32_t n, int32_t alignment) {
    uint32_t addr = (bump + alignment - 1) & ~(alignment - 1);
    bump = addr + n;
    assert(bump < base + size);
    return addr;
}
void mem_default_free(uint32_t) {}

namespace render {
void guest_flush() { ++flushed; }
void invalidate(uint32_t flags, uint32_t addr, uint32_t n) {
    assert(flags == 7 && n && n < 0x10000000);
    invalidated.push_back({addr, n});
}
}
namespace gx2 {
static bool g_render_thread = true, recording = false;
static uint32_t host_ops{}, publishes{};
static std::vector<std::pair<uint32_t, uint32_t>> recorded;
bool recording_display_list() { return recording; }
void publish_staged() { ++publishes; }
void draw_done(bool lazy, bool wait) { assert(!lazy && wait); ++idle; }
#include "gx2/generic_dma.inc"
void emit_host(Op op, std::initializer_list<uint32_t>) {
    assert(op == OP_DMA_DIRTY);
    ++host_ops;
    if (!g_render_thread) dma::invalidate_writes();
}
void emit(Op op, const uint32_t* p, uint32_t n) {
    if (op == OP_INVALIDATE) { assert(n == 3 && p[0] == 2); return; }
    assert(op == OP_SEMAPHORE && n == 2);
    if (!g_render_thread && !recording) dma::execute_semaphore(p[0], p[1]);
    else recorded.emplace_back(p[0], p[1]);
}
}
using namespace gx2;
#undef HLE
#define HLE(lib, name) static void name(Cpu* c)
#include "gx2/generic_dma_services.inc"

static Cpu call(void (*fn)(Cpu*), uint32_t a = 0, uint32_t b = 0, uint32_t d = 0, uint32_t e = 0) {
    Cpu c{};
    c.r[3] = a; c.r[4] = b; c.r[5] = d; c.r[6] = e;
    fn(&c);
    return c;
}
static uint64_t result(Cpu c) { return arg64(&c, 3); }

static void check_transfers() {
    for (unsigned i = 0; i < 32; ++i) mem::ptr(src)[i] = i + 1;
    for (unsigned swap = 0; swap < 4; ++swap) {
        const auto ticket = result(call(DMAECopyMem, dst, src, 8, swap));
        assert(ticket == start + swap);
        assert(result(call(DMAEGetLastSubmittedTimeStamp)) == ticket);
        assert(result(call(DMAEGetRetiredTimeStamp)) == ticket);
        assert(call(DMAEWaitDone, ticket >> 32, uint32_t(ticket)).r[3] == 1);
        for (unsigned i = 0; i < 32; ++i)
            assert(mem::ptr(dst)[i] == mem::ptr(src)[i ^ ((1u << swap) - 1)]);
    }
    assert(host_ops == 1);
    dma::invalidate_writes();
    assert(invalidated.size() == 1 && invalidated.back().addr == dst && invalidated.back().size == 32);
    call(DMAEFillMem, dst, 0x10203040, 4);
    assert(ld32(dst) == 0x10203040 && ld32(dst + 12) == 0x10203040);
    call(DMAECopyMem, src + 4, src, 7);
    for (unsigned i = 0; i < 28; ++i) assert(mem::ptr(src + 4)[i] == i + 1);
    call(DMAECopyMem, src, src + 4, 7, 2);
    for (unsigned i = 0; i < 28; ++i) assert(mem::ptr(src)[i] == (i ^ 3) + 1);
    assert(result(call(DMAECopyMem, 0, 0, 0)) != 0);
    dma::invalidate_writes();
    assert(invalidated.size() == 3 && invalidated.back().addr == src && invalidated.back().size == 32);
    invalidated.clear();
}

static void check_semaphores() {
    // WAIT is captured, then executed on a renderer before the guest starts DMA.
    recording = true;
    call(GX2SetSemaphore, sem, 0);
    assert(recorded.size() == 1 && !flushed);
    auto [addr, action] = recorded.front();
    std::thread consumer([&] { dma::execute_semaphore(addr, action); });
    while (!flushed) std::this_thread::yield();
    const auto prior = host_ops;
    call(DMAECopyMem, dst + 16, src + 16, 4);
    call(DMAECopyMem, dst, src, 4);
    call(DMAESemaphore, sem, 1);
    consumer.join();
    assert(!ld64(sem) && !memcmp(mem::ptr(src), mem::ptr(dst), 32));
    assert(recorded.size() == 1 && host_ops == prior + 1);
    assert(invalidated.size() == 1 && invalidated.back().addr == dst && invalidated.back().size == 32);
    call(DMAESemaphore, sem, 1);
    call(DMAESemaphore, sem, 1);
    assert(*mem::ptr(sem) == 2);
    dma::execute_semaphore(addr, action);
    assert(*mem::ptr(sem) == 1);
    dma::execute_semaphore(addr, action);
    assert(!ld64(sem));

    // Reverse the dependency. Copy must wait for the GPU and read the new data.
    const auto before = result(call(DMAEGetRetiredTimeStamp));
    call(DMAESemaphore, sem, 0);
    const auto ticket = result(call(DMAECopyMem, dst, src, 1));
    assert(ticket > before && result(call(DMAEGetRetiredTimeStamp)) == before);
    assert(!dma::queue().wait_done(ticket, 1));
    assert(!dma::queue().gpu_wait(sem, 1) && !ld64(sem));
    call(GX2SetSemaphore, sem, 1);
    assert(recorded.size() == 2 && !idle);
    recording = false;
    st32(src, 0xaabbccdd);
    assert(ld32(dst) != ld32(src));
    std::thread waiter([&] { assert(call(DMAEWaitDone, ticket >> 32, uint32_t(ticket)).r[3] == 1); });
    while (!blocked) std::this_thread::yield();
    dma::execute_semaphore(recorded[1].first, recorded[1].second);
    waiter.join();
    assert(idle == 1 && !blocked && ld32(dst) == 0xaabbccdd && !ld64(sem));
    assert(result(call(DMAEGetRetiredTimeStamp)) == ticket);

    g_render_thread = false;
    call(GX2SetSemaphore, sem, 0);
    assert(dma::inline_wait == sem);
    call(DMAEFillMem, dst, 0x12345678, 4);
    call(DMAESemaphore, sem, 1);
    dma::before_inline_command(OP_DRAW);
    assert(!ld64(sem) && ld32(dst) == 0x12345678 && !dma::inline_wait);
    assert(!errors);
}

static void check_errors() {
    const auto before = result(call(DMAEGetLastSubmittedTimeStamp));
    assert(!result(call(DMAECopyMem, dst, src, 0x40000001)));
    assert(!result(call(DMAECopyMem, dst, src, 1, 3)));
    assert(!result(call(DMAECopyMem, dst, src, 1, 4)));
    assert(!result(call(DMAECopyMem, dst, 0xfffffffe, 1)));
    assert(!result(call(DMAEFillMem, mem::kMem2End - 4, 1, 2)));
    call(DMAESemaphore, sem + 4, 1);
    call(GX2SetSemaphore, sem, 2);
    assert(result(call(DMAEGetLastSubmittedTimeStamp)) == before);
    assert(ld32(dst) == 0x12345678 && errors == 7);
}

static void check_mip_pitch() {
    using F = Latte::E_GX2SURFFMT;
    using T = Latte::E_GX2TILEMODE;
    using namespace gx2::resources;
    constexpr uint32_t p = base + 512, out = base + 1024;
    unsigned aligned = 0;
    for (auto fmt : {F::R8_G8_B8_A8_UNORM, F::BC1_UNORM, F::BC3_UNORM}) {
        for (auto tile : {T::TM_LINEAR_ALIGNED, T::TM_1D_TILED_THIN1, T::TM_2D_TILED_THIN1}) {
            auto* s = descriptor(p);
            *s = {};
            s->width = 128; s->height = 64; s->depth = 1; s->numLevels = 7;
            s->dim = Latte::E_DIM::DIM_2D; s->format = fmt; s->tileMode = tile;
            assert(create(p, 0x3801, false));
            for (uint32_t i = 0; i < 7; ++i) {
                Info info{};
                gx2calc::CalculateSurfaceInfo(s, i, &info);
                assert(mip_pitch(p, i) == info.pitch && info.pitch);
                assert(open_window(p, i, 0, 0, out, out + 4));
                const auto& w = windows.at(ld32(out));
                const auto pitch = info.pitch * w.bytes;
                assert(w.pitch == pitch);
                if (pitch != (uint32_t(s->pitch) * w.bytes) >> i) ++aligned;
                const uint32_t offset = (w.rows - 1) * pitch + (w.columns - 1) * w.bytes;
                *mem::ptr(ld32(out + 4) + offset) = 0x72;
                assert(close_window(ld32(out)));
                assert(open_window(p, i, 0, 0, out, out + 4));
                assert(*mem::ptr(ld32(out + 4) + offset) == 0x72);
                assert(close_window(ld32(out)));
            }
            assert(!mip_pitch(p, 7) && !mip_pitch(0, 0));
            destroy(p);
        }
    }
    assert(aligned > 0);
}

static void check_streaming() {
    using namespace gx2::resources;
    constexpr uint32_t p = base + 512, out = base + 1024;
    constexpr uint32_t mips = base + 0x10000, image = base + 0x30000;
    for (auto fmt : {Latte::E_GX2SURFFMT::BC1_UNORM, Latte::E_GX2SURFFMT::R8_G8_B8_A8_UNORM}) {
        auto* s = descriptor(p);
        *s = {};
        s->width = 128; s->height = 128; s->depth = 1; s->numLevels = 8;
        s->dim = Latte::E_DIM::DIM_2D; s->format = fmt;
        s->tileMode = Latte::E_GX2TILEMODE::TM_2D_TILED_THIN1;
        gx2calc::CalcSurfaceSizeAndAlignment(s);
        const uint32_t bytes = s->mipSize;
        assert(bytes && bytes < image - mips);
        assert(create(p, 0x43001, true, 0, mips));
        assert(!s->imagePtr && s->mipPtr == mips && !owned.count(p));
        assert(!region(*s, 0).size && region(*s, -1).size == bytes);
        assert(!open_window(p, 0, 0, 0, out, out+4));
        assert(!ld32(out) && !ld32(out+4));
        for (int i = 1; i < 8; ++i) {
            const auto part = region(*s, i);
            assert(part.addr == mips + (i == 1 ? 0u : uint32_t(s->mipOffset[i-1])));
            assert(part.size && part.addr + part.size <= mips + bytes);
            memset(mem::ptr(part.addr), i, part.size);
            assert(open_window(p, i, 0, 0, out, out+4));
            assert(*mem::ptr(ld32(out+4)) == i);
            assert(close_window(ld32(out)));
        }
        assert(!create(p, 0x43001, true, 0xffffffffu, mips));
        assert(!create(p, 0x43001, true, image, mem::kMem2End - 1));
        assert(!s->imagePtr && s->mipPtr == mips);
        assert(create(p, 0x43001, true, image, mips));
        assert(region(*s, 0).addr == image && region(*s, 1).addr == mips);
        assert(create(p, 0x43001, true, image, 0));
        assert(region(*s, 0).addr == image && !region(*s, 1).size && !region(*s, -1).size);
        destroy(p);
        assert(!s->imagePtr && !s->mipPtr && !owned.count(p));
    }
}

int main(int argc, char**) {
#ifdef _WIN32
    void* mapped = VirtualAlloc(mem::ptr(base), size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
#else
    void* mapped = mmap(mem::ptr(base), size, PROT_READ | PROT_WRITE, MAP_ANONYMOUS | MAP_PRIVATE, -1, 0);
#endif
    assert(mapped == mem::ptr(base));
    if (argc > 1) check_streaming();
    else {
        check_transfers();
        check_semaphores();
        check_errors();
        check_mip_pitch();
    }
#ifdef _WIN32
    VirtualFree(mapped, 0, MEM_RELEASE);
#else
    munmap(mapped, size);
#endif
}
