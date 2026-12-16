// Linux host test of the guest descriptor ABI and actual generic HLE functions.
#include "gx2/gx2_regs.h"
#include "gx2/generic_surfaces.h"
#include "gx2/generic_gpu.h"
#include "gfx/deko/cpu_surface_copy.h"
#include <cassert>
#include <cstdio>
#include <sys/mman.h>
#undef HLE
#define HLE(lib, name) static void name(Cpu* c)
using gx2::set_regs;
#include "gx2/generic_buffers.inc"

namespace {
constexpr uint32_t buf = 0x10000000, storage = buf + 0x1000;
uint32_t allocation, frees, drains;
std::vector<uint32_t> payload;
gx2::Op last;
}
void log_msg(const char*, ...) { assert(false); }
void gx2::set_regs(uint32_t first, const uint32_t* p, uint32_t n) {
    payload.assign(p, p + n);
    assert(first == mmSQ_VTX_ATTRIBUTE_BLOCK_START + 14);
}
void gx2::emit(Op op, const uint32_t* p, uint32_t n) { last = op; payload.assign(p, p + n); }
void gx2::wait_for_buffer_users() { ++drains; }
uint32_t mem_default_alloc(uint32_t n, int32_t align) { assert(align == 256); allocation = n; return storage; }
void mem_default_free(uint32_t p) { assert(p == storage); ++frees; }
PpcFunc dispatch::lookup(uint32_t p) { assert(p == 4 || p == 8); return +[](Cpu*) {}; }
uint32_t guest_call(Cpu*, uint32_t p, std::initializer_list<uint32_t> a) {
    auto x = a.begin();
    if (p == 4) {
        assert(a.size() == 3 && x[1] == 64 && x[2] == 256);
        return storage;
    }
    assert(p == 8 && a.size() == 2 && x[1] == storage);
    ++frees;
    return 0;
}

static void buffers() {
    assert(mmap(mem::ptr(buf), 65536, PROT_READ | PROT_WRITE,
                MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == mem::ptr(buf));
    auto call = [](PpcFunc fn, std::initializer_list<uint32_t> args) {
        Cpu c{};
        std::copy(args.begin(), args.end(), c.r + 3);
        fn(&c);
        return c.r[3];
    };
    assert(!call(GX2RCreateBuffer, {0}));
    assert(!call(GX2RCreateBuffer, {0x4ffffff8}));
    st32(buf + 4, UINT32_MAX);
    st32(buf + 8, 2);
    assert(!call(GX2RCreateBuffer, {buf}));
    st32(buf, 0x30);
    st32(buf + 4, 2);
    st32(buf + 8, 17);
    assert(call(GX2RCreateBuffer, {buf}) && allocation == 64 && ld32(buf + 12) == storage);
    assert(!call(GX2RCreateBuffer, {buf}));
    assert(call(GX2RLockBufferEx, {buf, 1u << 22}) == storage);
    call(GX2RUnlockBufferEx, {buf, 0});
    assert(payload.empty());
    assert(call(GX2RLockBufferEx, {buf, 0}) == storage);
    call(GX2RUnlockBufferEx, {buf, 0});
    assert(last == gx2::OP_INVALIDATE && payload[1] == storage && payload[2] == 34);
    call(GX2RSetAttributeBuffer, {buf, 2, 8, 4});
    assert(payload[0] == storage + 4 && payload[1] == 29 && payload[2] == (8u << 11));
    call(GX2RDrawIndexed, {4, buf, 4, 3, 5, 1, 2});
    assert(last == gx2::OP_DRAW_INDEXED);
    assert((payload == std::vector<uint32_t>{4, 3, 4, storage + 10, 1, 2}));
    payload.clear();
    call(GX2RDrawIndexed, {4, buf, 9, 3, 16, 1, 2});
    assert(payload.empty());
    call(GX2RDestroyBufferEx, {buf, 0});
    call(GX2RDestroyBufferEx, {buf, 0});
    assert(frees == 1 && drains == 1 && ld32(buf + 12) == 0);
    call(GX2RSetAllocator, {4, 8});
    assert(call(GX2RCreateBuffer, {buf}));
    call(GX2RSetAllocator, {0, 0});
    call(GX2RDestroyBufferEx, {buf, 0});
    assert(frees == 2 && drains == 2);
    assert(call(GX2RCreateBuffer, {buf}));
    call(GX2RDestroyBufferEx, {buf, 1u << 23});
    assert(frees == 2 && ld32(buf + 12) == storage);
    assert(call(GX2GetSurfaceFormatBits, {0x31}) == 4);
    assert(call(GX2GetSurfaceFormatBits, {0x32}) == 8);
    st32(buf + 8, 0x80000041);
    call(GX2InitSamplerFilterAdjust, {buf, 1, 5, 3});
    assert(ld32(buf + 8) == (0x80000041 | (1 << 14) | (5 << 15) | (3 << 18)));
}
static void regions() {
    using namespace gx2::extra;
    Region sub;
    assert(clip(sub, -2, 5, 12, 14, 4, -1, 64, 32, 64, 32));
    assert(sub.sx == 0 && sub.sy == 6 && sub.dx == 6 && !sub.dy && sub.width == 12 && sub.height == 8);
    assert(!clip(sub, INT32_MIN, 0, INT32_MAX, 32, INT32_MAX, 0, 64, 32, 64, 32));
    GX2Surface src{};
    src.dim = Latte::E_DIM::DIM_2D;
    src.width = 64; src.height = 32; src.depth = 1; src.numLevels = 1;
    src.format = Latte::E_GX2SURFFMT::R8_G8_B8_A8_UNORM;
    src.tileMode = Latte::E_GX2TILEMODE::TM_LINEAR_SPECIAL;
    src.resFlag = 1;
    gx2calc::CalcSurfaceSizeAndAlignment(&src);
    auto dst = src;
    dst.tileMode = Latte::E_GX2TILEMODE::TM_2D_TILED_THIN1;
    gx2calc::CalcSurfaceSizeAndAlignment(&dst);
    std::vector<uint8_t> in(src.imageSize), out(src.imageSize), tiled(dst.imageSize);
    for (unsigned i = 0; i < in.size(); ++i) in[i] = uint8_t(1 + i % 255);
    using gfxdk::cpu_copy::copy_texels;
    assert(copy_texels(&src, in.data(), 0, 0, &dst, tiled.data(), 0, 0, 13, 7, 3, 4, 16, 17));
    assert(copy_texels(&dst, tiled.data(), 0, 0, &src, out.data(), 0, 0, 64, 32));
    for (unsigned i = 0; i < out.size(); ++i) {
        unsigned x = i / 4 % 64, y = i / 256;
        assert(out[i] == ((x >= 16 && x < 29 && y >= 17 && y < 24) ? in[i - (64*13 + 13)*4] : 0));
    }
    assert(compare(0x101, 0xff, 2, 1) && !compare(0x101, 0xff, 4, 1));
    alignas(8) uint8_t data[64]{};
    uint64_t delta = 0;
    publish(data, 152);
    assert(!samples(data, delta));
    publish(data + 8, 198);
    assert(samples(data, delta) && delta == 46);
}
int main() {
    buffers();
    regions();
    puts("GX2 buffer callbacks, draws, subrectangles, counters and fence tests passed");
}
