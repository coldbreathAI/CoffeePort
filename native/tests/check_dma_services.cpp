// Host substitutes only the GPU backend, command transport and guest scheduler.
#include "gx2/generic_display.h"
#include "gx2/generic_gpu.h"
#include "gx2/generic_surfaces.h"
#include "gx2/generic_dma.h"
#include "gx2/generic_packets.h"
#include "gx2/gx2_regs.h"
#include "gx2_texture_regs.h"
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
uint32_t mem::runtime_alloc(uint32_t n, uint32_t align) { return mem_default_alloc(n, int32_t(align)); }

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
static std::vector<uint32_t> condition;
static std::vector<uint32_t> stamp_command;
static std::vector<uint32_t> scan_command;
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
    if (op == OP_COPY_TO_SCAN) {
        assert(n == 1 + sizeof(GX2::GX2ColorBuffer) / 4);
        scan_command.assign(p, p + n);
        return;
    }
    if (op == OP_USER_STAMP) {
        assert(n == 5);
        stamp_command.assign(p, p + n);
        return;
    }
    if (op == OP_CONDITIONAL) {
        condition.clear();
        if (n) condition.assign(p, p + n);
        return;
    }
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

// Keep real descriptor/slot handling and capture only the backend bindings.
using namespace Latte;
static uint32_t bound[4]{}, list[2]{};
static float fa(Cpu* c, int i) { return float(c->f[1+i].ps0); }
static void uniform_block(uint32_t start, uint32_t slot, uint32_t address, uint32_t bytes) {
    bound[0] = start; bound[1] = slot; bound[2] = address; bound[3] = bytes;
}
extern "C" void imp_gx2_GX2BeginDisplayListEx(Cpu* c) { list[0] = arg(c, 0); list[1] = arg(c, 1); }
extern "C" void imp_gx2_GX2CallDisplayList(Cpu* c) { imp_gx2_GX2BeginDisplayListEx(c); }
extern "C" void imp_gx2_GX2DirectCallDisplayList(Cpu* c) { imp_gx2_GX2BeginDisplayListEx(c); }
extern "C" void imp_gx2_GX2EndDisplayList(Cpu* c) { ret(c, 32); }
void gx2::wait_for_buffer_users() {}
void gx2::set_regs(uint32_t, const uint32_t*, uint32_t) {}
static std::vector<uint32_t> calls;
static uint32_t allocating_surface = 0;
static bool fail_surface = false;
static bool capture_enabled = false;
static uint32_t capture_waits = 0, capture_flushes = 0;
static void capture_draw_done(Cpu*) { ++capture_waits; }
static void capture_flush(Cpu*) { ++capture_flushes; }
static std::vector<std::vector<uint32_t>> debug_events;
PpcFunc dispatch::lookup(uint32_t fn) {
    return (fn >= 10 && fn <= 13) || (fn >= 101 && fn <= 111) ? +[](Cpu*) {} : nullptr;
}
uint32_t guest_call(Cpu*, uint32_t fn, std::initializer_list<uint32_t> args) {
    assert(dispatch::lookup(fn));
    if (fn >= 101) {
        if (fn == 105) return capture_enabled;
        if (fn == 103) capture_enabled = true;
        if (fn == 104) capture_enabled = false;
        std::vector<uint32_t> event{fn};
        event.insert(event.end(), args.begin(), args.end());
        debug_events.emplace_back(event);
        return 0;
    }
    calls.push_back(fn);
    if (allocating_surface) {
        assert(resources::resource_mutex.try_lock());
        resources::resource_mutex.unlock();
        assert(buffers::mutex.try_lock());
        buffers::mutex.unlock();
        assert(args.begin()[0] & (1u << 29));
        if (!(fn & 1)) {
            assert(args.size() == 3 && args.begin()[1] >= 1024 && args.begin()[2] >= 64);
            assert(!resources::create(allocating_surface, 0x3801, false));
            resources::destroy(allocating_surface);
            assert(resources::owned.count(allocating_surface));
            return fail_surface ? mem::kMem2End - 4 : base + 0x10000;
        }
        assert(args.size() == 2 && args.begin()[1] == base + 0x10000);
        assert(!resources::owned.count(allocating_surface));
        return 0;
    }
    if (!(fn & 1)) {
        assert(args.size() == 3 && args.begin()[1] == 64 && args.begin()[2] == 256);
        return base + fn * 256;
    }
    assert(args.size() == 2 && args.begin()[1] == base + (fn - 1) * 256);
    return 0;
}
#include "gx2/generic_buffers.inc"
#include "gx2/generic_device_api.inc"
#include "gx2/generic_scan.inc"
#include "gx2/generic_capture.inc"
#include "gx2/generic_predication.inc"
#include "gx2/generic_user_stamp.inc"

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
    auto old_timeout = call(DMAEGetTimeout).r[3];
    call(DMAESetTimeout, 6);
    assert(call(DMAEGetTimeout).r[3] == 6);
    call(DMAESetTimeout, old_timeout);
    assert(result(call(DMAEFillMemPhys, dst, 0xaabbccdd, 4)));
    assert(ld32(dst) == 0xaabbccdd && ld32(dst+12) == 0xaabbccdd);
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
                const auto bytes=fmt==F::BC1_UNORM ? 8u : fmt==F::BC3_UNORM ? 16u : 4u;
                assert(mip_slice_size(p,i)==info.pitch*info.height*bytes);
                assert(!mip_slice_size(p,7)&&!mip_slice_size(0,i));
                const uint32_t saved=s->swizzle;
                s->swizzle=0x30400;
                assert(swizzle_offset(p,i)==(tile==T::TM_2D_TILED_THIN1&&i<3?1024u:0u));
                s->swizzle=saved;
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

static void check_resources() {
    const uint32_t p = base + 0x300, a = base + 0x500;
    st32(p, buffers::kAllocated | buffers::kLocked | 1);
    st32(p+4, 8); st32(p+8, 16); st32(p+12, 0);
    assert(!call(GX2RCreateBufferUserMemory, p, a, 127).r[3]);
    assert(!call(GX2RCreateBufferUserMemory, p, 0xfffffffe, 128).r[3]);
    assert(call(GX2RCreateBufferUserMemory, p, a, 128).r[3]);
    assert(ld32(p) == 1 && ld32(p+12) == a && call(GX2RIsUserMemory, ld32(p)).r[3]);
    call(GX2RInvalidateMemory, 1, a, 128);
    call(GX2RSetVertexUniformBlock, p, 3, 32);
    assert(bound[0] == mmSQ_VTX_UNIFORM_BLOCK_START && bound[1] == 3 && bound[2] == a+32 && bound[3] == 96);
    call(GX2RSetPixelUniformBlock, p, 4, 64);
    assert(bound[0] == mmSQ_PS_UNIFORM_BLOCK_START && bound[2] == a+64);
    call(GX2RSetGeometryUniformBlock, p, 5, 120);
    assert(bound[0] == mmSQ_GS_UNIFORM_BLOCK_START && bound[3] == 8);
    call(GX2RSetPixelUniformBlock, p, 4, 128);
    assert(bound[0] == mmSQ_GS_UNIFORM_BLOCK_START);
    call(GX2RBeginDisplayListEx, p, 0, 0);
    assert(list[0] == a && list[1] == 128);
    call(GX2RCallDisplayList, p, 64);
    call(GX2RDirectCallDisplayList, p, 132);
    assert(list[1] == 64 && call(GX2REndDisplayList, p).r[3] == 32);
    call(GX2RDestroyBufferEx, p, 0);
    assert(ld32(p+12) == a);
    Cpu c{}; c.r[3] = a; c.r[4] = 1; c.f[1].ps0 = 1.5;
    st32(a, 0x55); st32(a+8, 0x77);
    GX2InitSamplerRoundingMode(&c);
    GX2InitSamplerLODAdjust(&c);
    assert(ld32(a) == 0x80000055 && ld32(a+8) == 0x13000077);
}
static void check_device_api() {
    constexpr uint32_t p = base + 1024;
    constexpr uint32_t bits[] = {
        8, 8, 16, 16, 16, 32, 32, 32, 32, 32, 32, 32, 64, 64, 64, 64, 96, 96, 128, 128
    };
    for (unsigned i = 0; i < 32; ++i)
        assert(call(GX2GetAttribFormatBits, i | 0x300).r[3] == (i < 20 ? bits[i] : 0));
    constexpr uint64_t allowed[] = {0x3fff8dfe4bffe6ull, 0xdee49fde2ull, 0x10024020, 0xe000100};
    for (unsigned fmt = 0; fmt < 64; ++fmt)
        for (unsigned use = 0; use < 4; ++use)
            assert(call(GX2CheckSurfaceUseVsFormat, 1 << use, 0x400 | fmt).r[3] == ((allowed[use] >> fmt) & 1));
    assert(!call(GX2RSurfaceExists, p).r[3]);
    st32(p+0x1c, 1 << 11);
    st32(p+0x20, 64);
    st32(p+0x24, base+2048);
    assert(call(GX2RSurfaceExists, p).r[3]);
    st32(p+0x24, mem::kMem2End - 4);
    assert(!call(GX2RSurfaceExists, p).r[3] && !call(GX2RSurfaceExists, p+1).r[3]);
    st32(p+0x24, base+2048);
    st32(p+0x1c, 1);
    assert(!call(GX2RSurfaceExists, p).r[3]);

    assert(!call(GX2IsVideoOutReady).r[3]);
    display::main_core = 0;
    assert(call(GX2IsVideoOutReady).r[3]);
    display::reset_gamma();
    assert(display::set_gamma(false, 1.5f) && display::set_gamma(true, 0.75f));
    st32(p, 0x12345678);
    assert(!call(GX2GetLastFrameGammaA, 1, p).r[3] && ld32(p) == 0x12345678);
    {
        display::mark_scan_output(1);
        display::mark_scan_output(4);
        display::Presentation frame(display::capture_gamma());
        assert(display::set_gamma(false, 2.f) && display::set_gamma(true, 0.5f));
        assert(display::output_exponent(false, 3.f) == 2.f);
        assert(display::output_exponent(true, 3.f) == 4.f);
        frame.commit();
    }
    assert(display::output_exponent(false, 3.f) == 1.5f);
    assert(!call(GX2GetLastFrameGammaB, 1, p).r[3] && ld32(p) == 0x12345678);
    for (auto read : {GX2GetLastFrameGamma, GX2GetLastFrameGammaA}) {
        assert(call(read, 1, p).r[3] && ld32(p) == 0x3fc00000);
        assert(call(read, 4, p).r[3] && ld32(p) == 0x3f400000);
        assert(!call(read, 2, p).r[3] && ld32(p) == 0x3f400000);
        assert(!call(read, 1, p + 1).r[3] && !call(read, 1, 0xfffffffe).r[3]);
    }
    {
        display::mark_scan_output(2);
        display::mark_scan_output(8);
        display::Presentation frame(display::capture_gamma());
        frame.commit();
    }
    assert(call(GX2GetLastFrameGammaB, 1, p).r[3] && ld32(p) == 0x40000000);
    assert(call(GX2GetLastFrameGammaB, 4, p).r[3] && ld32(p) == 0x3f000000);
    assert(call(GX2GetLastFrameGammaA, 1, p).r[3] && ld32(p) == 0x3fc00000);
    display::reset_gamma();
    assert(!call(GX2GetLastFrameGammaB, 1, p).r[3]);
    call(GX2SetGPUTimeout, 17);
    assert(call(GX2GetGPUTimeout).r[3] == 17 && display::wait_budget_ms() == 17);
    call(GX2SetGPUTimeout, UINT32_MAX);
    assert(call(GX2GetGPUTimeout).r[3] == UINT32_MAX && display::wait_budget_ms() == UINT32_MAX);
    for (uint32_t i = 0; i < 4; ++i) {
        assert(call(GX2SetMiscParam, i, 2).r[3]);
        assert(call(GX2GetMiscParam, i).r[3] == 2);
    }
    assert(!call(GX2SetMiscParam, 1, 3).r[3] && call(GX2GetMiscParam, 1).r[3] == 2);
    assert(!call(GX2SetMiscParam, 4, 1).r[3] && call(GX2GetMiscParam, 4).r[3] == UINT32_MAX);
    display::reset_wait_settings();
    assert(call(GX2GetGPUTimeout).r[3] == 10000 && call(GX2GetMiscParam, 2).r[3] == 1000);
    call(GX2SetMiscParam, 2, 35);
    call(GX2SetMiscParam, 3, 5);
    display::observe_backlog(5, 34);
    display::observe_backlog(4, 36);
    assert(!call(GX2GetMiscParam, 0).r[3]);
    display::observe_backlog(5, 35);
    assert(call(GX2GetMiscParam, 0).r[3] == 1 && !display::stop_waiting());
    call(GX2SetMiscParam, 1, 0);
    assert(display::stop_waiting());
    const auto drains = capture_waits;
    recording = true;
    call(GX2ResetGPU, 0);
    recording = false;
    assert(capture_waits == drains && display::stop_waiting());
    call(GX2ResetGPU, 0);
    assert(capture_waits == drains + 1 && call(GX2GetMiscParam, 2).r[3] == 35);
    assert(!display::stop_waiting());
    display::stopping = true;
    call(GX2ResetGPU, 0);
    assert(capture_waits == drains + 1 && display::stop_waiting());
    assert(!dma::queue().gpu_wait(sem, UINT32_MAX));
    display::reset_wait_settings();
}

static void check_allocator_pairing() {
    constexpr uint32_t p = base + 2048;
    st32(p + 4, 8);
    st32(p + 8, 4);
    call(GX2SetDefaultAllocator, 10, 11);
    call(GX2SetDefaultAllocator, 42, 43); // leave previous pair intact
    assert(call(GX2RCreateBuffer, p).r[3]);
    call(GX2RSetAllocator, 12, 13);
    call(GX2RDestroyBufferEx, p);
    assert(call(GX2RCreateBuffer, p).r[3]);
    call(GX2RSetAllocator, 0, 0);
    call(GX2RDestroyBufferEx, p);
    assert(call(GX2RCreateBuffer, p).r[3]);
    call(GX2SetDefaultAllocator, 0, 0);
    call(GX2RDestroyBufferEx, p);
    assert(calls == std::vector<uint32_t>({10,11,12,13,10,11}));
    calls.clear();
    allocating_surface = base + 0x4000;
    auto* surface = resources::descriptor(allocating_surface);
    *surface = {};
    surface->width = 16;
    surface->height = 16;
    surface->depth = 1;
    surface->numLevels = 2;
    surface->dim = Latte::E_DIM::DIM_2D;
    surface->format = Latte::E_GX2SURFFMT::R8_G8_B8_A8_UNORM;
    surface->tileMode = Latte::E_GX2TILEMODE::TM_LINEAR_ALIGNED;
    Cpu cpu{};
    const auto allocate = [&] {
        return resources::create(allocating_surface, 0x3801, false, 0, 0, &cpu);
    };
    call(GX2SetDefaultAllocator, 10, 11);
    fail_surface = true;
    assert(!allocate() && resources::owned.empty() && !surface->imagePtr);
    fail_surface = false;
    assert(allocate() && surface->imagePtr == base + 0x10000 && surface->mipPtr);
    assert(call(GX2RSurfaceExists, allocating_surface).r[3]);
    call(GX2RSetAllocator, 12, 13);
    assert(!allocate());
    resources::destroy(allocating_surface, &cpu);
    assert(!call(GX2RSurfaceExists, allocating_surface).r[3]);
    assert(allocate());
    call(GX2RSetAllocator, 0, 0);
    resources::destroy(allocating_surface, &cpu);
    assert(allocate());
    resources::destroy(allocating_surface, &cpu, 1 << 23);
    assert(resources::create(allocating_surface, 0x3801, true, base + 0x20000, 0, &cpu));
    resources::destroy(allocating_surface, &cpu);
    assert(resources::owned.empty());
    assert(calls == std::vector<uint32_t>({10,10,11,12,13,10}));
    call(GX2SetDefaultAllocator, 0, 0);
    allocating_surface = 0;
}

static void check_scan_buffers() {
    constexpr uint32_t out = base + 0x4000, data = base + 0x10000;
    Cpu cpu{};
    const uint32_t widths[] = {0, 640, 854, 1280, 1280, 1920};
    for (uint32_t mode = 1; mode <= 5; ++mode) {
        for (auto fmt : {8u, 25u, 26u, 27u, 0x41au}) {
            const auto one = scan::describe(false, mode, fmt, 1);
            assert(one.buffer.surface.width == widths[mode]);
            assert(one.buffer.surface.height == (mode <= 2 ? 480 : mode == 5 ? 1080 : 720));
            assert(one.total && one.total * 3 == scan::describe(false, mode, fmt, 3).total);
            assert(one.buffer.reg_info && one.buffer.reg_size && one.buffer.surface.pitch >= widths[mode]);
        }
    }
    assert(!scan::describe(false, 0, 26, 1).total && !scan::describe(true, 1, 26, 4).total);
    for (uint32_t target : {1u, 4u}) {
        const bool pad = target == 4;
        cpu.r[3] = pad ? 1 : 3;
        cpu.r[4] = 0x41a;
        cpu.r[5] = 2;
        cpu.r[6] = out;
        cpu.r[7] = out + 4;
        scan::calculate(&cpu, pad);
        const auto bytes = ld32(out);
        assert(bytes && !ld32(out + 4));
        cpu.r[5] = cpu.r[3];
        cpu.r[3] = data;
        cpu.r[4] = bytes;
        cpu.r[6] = 0x41a;
        cpu.r[7] = 2;
        scan::set(&cpu, pad);
        call(GX2GetCurrentScanBuffer, target, out);
        assert(ld32(out + 4) == (pad ? 854u : 1280u));
        assert(ld32(out + 0x24) == data && ld32(out + 0x20) == bytes / 2);
        assert(ld32(out + 0x1c) == 11 && ld32(out + 0x7c) == 1);
        call(GX2MarkScanBufferCopied, target);
        assert(scan_command.back() == target && !std::memcmp(mem::ptr(out), scan_command.data(), 0x9c));
        scan_command.clear();
        cpu.r[4] = bytes - 1;
        scan::set(&cpu, pad);
        call(GX2MarkScanBufferCopied, target);
        assert(scan_command.empty());
        call(GX2GetCurrentScanBuffer, target, out);
        assert(!ld32(out + 0x24));
    }
    call(GX2GetCurrentScanBuffer, 1, mem::kMem2End - 4);
    call(GX2GetCurrentScanBuffer, 1, mem::kHostStart - 4);
    call(GX2GetCurrentScanBuffer, 1, mem::kHostStart);
    call(GX2MarkScanBufferCopied, 2);
    assert(scan_command.empty());
}

static void check_capture() {
    const uint32_t previous_waits = capture_waits;
    Cpu cpu{};
    constexpr uint32_t table = base + 0x3000, label = table + 128;
    st32(table, 1);
    for (unsigned i = 1; i <= 11; ++i) st32(table + 4 * i, 100 + i);
    st32(table + 44, 99);
    assert(!call(_GX2DebugSetCaptureInterface, table).r[3]);
    st32(table + 44, 111);
    assert(!call(_GX2DebugSetCaptureInterface, mem::kMem2End - 12).r[3]);
    assert(!call(_GX2DebugSetCaptureInterface, mem::kHostStart - 4).r[3]);
    assert(call(_GX2DebugSetCaptureInterface, table).r[3]);
    assert(debug_events.size() == 1 && debug_events[0][0] == 102);
    std::memset(mem::ptr(table), 0, 48); // binding keeps a private copy
    std::memcpy(mem::ptr(label), "capture", 8);
    call(GX2NotifyMemAlloc, src, 16, 8);
    assert(debug_events.size() == 1);
    cpu.r[3] = base + 0x20000;
    cpu.r[4] = 4 << 20;
    cpu.r[5] = 3;
    cpu.r[6] = 0x1a;
    cpu.r[7] = 1;
    scan::set(&cpu, false);
    call(GX2DebugCaptureFrames, label, 2);
    *mem::ptr(label) = 'X';
    capture::swap(&cpu);
    assert(debug_events.size() == 3 && debug_events[1][0] == 103 && debug_events[2][0] == 109);
    assert(!std::memcmp(mem::ptr(debug_events[1][1]), "capture", 8));
    assert(ld32(debug_events[2][1] + 0x24) == base + 0x20000);
    call(GX2NotifyMemAlloc, src, 16, 8);
    call(GX2NotifyMemFree, src);
    call(GX2NotifyMemAlloc, mem::kMem2End - 1, 16, 8);
    assert(debug_events.size() == 5 && debug_events[3] == std::vector<uint32_t>({106, src, 16, 8}));
    assert(debug_events[4] == std::vector<uint32_t>({107, src}));
    capture::swap(&cpu);
    assert(capture_enabled && debug_events.back()[0] == 110);
    capture::swap(&cpu);
    assert(!capture_enabled && debug_events.back()[0] == 104);
    assert(capture_waits == previous_waits + 3 && capture_flushes == 1);
    call(GX2DebugCaptureFrame, label);
    capture::swap(&cpu);
    assert(capture_enabled);
    capture::swap(&cpu);
    assert(!capture_enabled && capture_waits == previous_waits + 5 && capture_flushes == 2);
    capture::reset(&cpu);
    assert(debug_events.back()[0] == 101);
    call(GX2DebugCaptureFrame, label);
    capture::swap(&cpu);
    assert(!capture_enabled && debug_events.back()[0] == 101);
    scan::reset();
}

static void check_shader_patch() {
    constexpr uint32_t list = base + 0x1000, shader = list + 0x400, data = list + 0x800;
    auto* words = reinterpret_cast<uint32_t*>(mem::ptr(list + 16));
    call(GX2PatchDisplayList, mem::kHostStart - 4, 1, 0, shader);
    const uint32_t regs[] = {mmSQ_PGM_START_FS, mmSQ_PGM_START_VS, mmSQ_PGM_START_VS,
                             mmSQ_PGM_START_GS, mmSQ_PGM_START_PS};
    const uint32_t offsets[] = {0xc, 0xd4, 0x58, 0x50, 0xa8};
    for (unsigned i = 0; i < 5; ++i) {
        words[0] = OP_SET_REGS | (3 << 8);
        words[1] = regs[i];
        words[2] = 77;
        words[3] = 8;
        st32(shader + offsets[i] - 4, 64);
        st32(shader + offsets[i], data);
        call(GX2PatchDisplayList, list, i + 1, 16, shader);
        assert(words[2] == (data >> 8) && words[3] == 8);
        st32(list + 16, 0xc0026900);
        st32(list + 20, regs[i] - 0xa000);
        st32(list + 24, 0);
        st32(list + 28, 8);
        call(GX2PatchDisplayList, list, i + 1, 16, shader);
        const auto packet = packets::context(words, 4);
        assert(packet.first == regs[i] && packet.count == 2);
        uint32_t values[2];
        packets::decode(values, words + 2, 2);
        assert(values[0] == data >> 8 && values[1] == 8);
        assert(!packets::context(words, 3).count);
        st32(list + 16, 0xc0026800);
        st32(list + 24, 79);
        call(GX2PatchDisplayList, list, i + 1, 16, shader);
        assert(ld32(list + 24) == 79);
    }
    words[0] = OP_SET_REG_PAIRS | (2 << 8);
    words[1] = regs[4];
    st32(shader + 0xa8, 0);
    st32(shader + 0xdc, 4);
    st32(shader + 0xe0, 16);
    st32(shader + 0xe4, data + 256);
    call(GX2PatchDisplayList, list, 5, 16, shader);
    assert(words[2] == ((data + 256) >> 8));
    words[2] = 73;
    call(GX2PatchDisplayList, list, 1, 16, shader);
    call(GX2PatchDisplayList, list, 5, 17, shader);
    call(GX2PatchDisplayList, list, 5, 0xfffffffc, shader);
    st32(shader + 0xe0, UINT32_MAX);
    call(GX2PatchDisplayList, list, 5, 16, shader);
    assert(words[2] == 73);
    words[1] = regs[2];
    st32(shader + 0x58, 0);
    st32(shader + 0xb0, 0);
    st32(shader + 0xb4, 4);
    st32(shader + 0xb8, 16);
    st32(shader + 0xbc, data + 256);
    call(GX2PatchDisplayList, list, 3, 16, shader);
    assert(words[2] == 73);
    st32(shader + 0xb0, 1 << 7);
    call(GX2PatchDisplayList, list, 3, 16, shader);
    assert(words[2] == ((data + 256) >> 8));
}

static void check_conditional() {
    constexpr uint32_t ptr = base + 0x2000;
    auto replay = [] { predicate::execute(condition.data(), unsigned(condition.size())); };
    auto* data = mem::ptr(ptr);
    extra::clear_query(data);
    call(GX2QueryBeginConditionalRender, 2, ptr, 1, 1);
    replay();
    assert(predicate::draw_enabled);
    extra::publish(data, 12);
    extra::publish(data + 8, 12);
    replay();
    assert(!predicate::draw_enabled);
    extra::publish(data + 8, 17);
    replay();
    assert(predicate::draw_enabled);
    call(GX2QueryBeginConditionalRender, 0, ptr, 0, 0);
    replay();
    assert(!predicate::draw_enabled);
    call(GX2QueryEndConditionalRender);
    replay();
    assert(predicate::draw_enabled);
    call(GX2QueryBeginConditionalRender, 2, UINT32_MAX, 0, 1);
    replay();
    assert(predicate::draw_enabled);
    for (auto type : {1u, 3u}) {
        extra::clear_query(data);
        call(GX2QueryBeginConditionalRender, type, ptr, 1, 0);
        extra::publish(data, extra::marker - 2);
        extra::publish(data + 8, 10);
        extra::publish(data + 16, 3);
        replay();
        assert(predicate::draw_enabled); // fourth word still outstanding
        extra::publish(data + 24, 15);
        replay();
        assert(!predicate::draw_enabled); // both advanced by five
        call(GX2QueryBeginConditionalRender, type, ptr, 0, 1);
        replay();
        assert(predicate::draw_enabled);
        extra::publish(data + 24, 14);
        replay();
        assert(!predicate::draw_enabled); // one primitive did not fit
        call(GX2QueryBeginConditionalRender, type, ptr, 0, 0);
        replay();
        assert(predicate::draw_enabled);
        call(GX2QueryEndConditionalRender);
        replay();
    }
}

static void check_user_stamp() {
    Cpu cpu{};
    const uint32_t ptr = base + 0x3000;
    cpu.r[3] = ptr;
    cpu.r[4] = 0xeeeeeeee; // the unoccupied argument alignment slot
    cpu.r[5] = 0x12345678;
    cpu.r[6] = 0x87654321;
    cpu.r[8] = 1;
    for (unsigned event = 0; event <= 2; ++event) {
        cpu.r[7] = event;
        st64(ptr, 0);
        GX2SubmitUserTimeStamp(&cpu);
        assert(!ld64(ptr) && stamp_command.size() == 5);
        user_stamp::execute(stamp_command.data(), 5);
        assert(ld32(ptr) == cpu.r[6] && ld32(ptr + 4) == cpu.r[5]);
        assert(idle == event && flushed == (event == 2));
        unsigned kind;
        assert(display::pending_pipe_events.pop(kind) && kind == (event ? 1 : 0));
    }
    st64(ptr, 0);
    stamp_command[0] = mem::kMem2End - 4;
    user_stamp::execute(stamp_command.data(), 5);
    stamp_command.clear();
    cpu.r[7] = 3;
    GX2SubmitUserTimeStamp(&cpu);
    cpu.r[3] = ptr + 1;
    cpu.r[7] = 0;
    GX2SubmitUserTimeStamp(&cpu);
    assert(stamp_command.empty() && !ld64(ptr));
    cpu.r[3] = ptr;
    cpu.r[8] = 0;
    GX2SubmitUserTimeStamp(&cpu);
    user_stamp::execute(stamp_command.data(), 5);
    auto& pipe = display::pending_pipe_events;
    assert(ld64(ptr) && !pipe.size());
    for (unsigned pass = 0; pass < 3; ++pass) {
        for (unsigned i = 0; i < pipe.capacity; ++i) assert(pipe.push(i % 2));
        assert(!pipe.push(0) && pipe.size() == pipe.capacity);
        unsigned next;
        for (unsigned i = 0; i < pipe.capacity; ++i) assert(pipe.pop(next) && next == i % 2);
        assert(!pipe.pop(next));
    }
}

int main(int argc, char** argv) {
#ifdef _WIN32
    void* mapped = VirtualAlloc(mem::ptr(base), size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
#else
    void* mapped = mmap(mem::ptr(base), size, PROT_READ | PROT_WRITE, MAP_ANONYMOUS | MAP_PRIVATE, -1, 0);
#endif
    assert(mapped == mem::ptr(base));
    if (argc > 1 && !std::strcmp(argv[1], "device")) {
        check_device_api();
        check_scan_buffers();
        check_capture();
        check_allocator_pairing();
        check_shader_patch();
        check_conditional();
        check_user_stamp();
    }
    else if (argc > 1) check_streaming();
    else {
        check_transfers();
        check_semaphores();
        check_errors();
        check_mip_pitch();
        check_resources();
    }
#ifdef _WIN32
    VirtualFree(mapped, 0, MEM_RELEASE);
#else
    munmap(mapped, size);
#endif
}
