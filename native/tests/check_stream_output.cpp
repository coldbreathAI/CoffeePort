// SPDX-License-Identifier: MPL-2.0
// Exercise the real HLE entry points with one page of synthetic descriptors.
#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstring>
#include <vector>
#include "../src/runtime.h"
#include "../src/gx2/gx2_cmd.h"
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <sys/mman.h>
#endif

#undef HLE_CALL_MARK
#undef HLE_BODY_CALL
#define HLE_CALL_MARK(c, name)
#define HLE_BODY_CALL(lib, name, c) hle_impl_##lib##_##name(c)
HleReg::HleReg(const char* l, const char* n, PpcFunc f) : lib(l), name(n), fn(f) {}
constexpr uint32_t base = mem::kMem2Start, bytes = 0x10000;
constexpr uint32_t mmVGT_STRMOUT_BUFFER_SIZE_0 = 0xa2b4;
constexpr uint32_t mmVGT_STRMOUT_BUFFER_BASE_0 = 0xa2b6;
constexpr uint32_t mmVGT_STRMOUT_BUFFER_OFFSET_0 = 0xa2b7;
constexpr uint32_t mmVGT_STRMOUT_DRAW_OPAQUE_BUFFER_FILLED_SIZE = 0xa2cb;
constexpr uint32_t mmVGT_MULTI_PRIM_IB_RESET_EN = 0xa2a5;
constexpr uint32_t mmSQ_PGM_START_VS = 0xa216, mmSQ_PGM_START_FS = 0xa225;
constexpr uint32_t mmSQ_VTX_SEMANTIC_0 = 0xa0e0, mmSQ_VTX_ATTRIBUTE_BLOCK_START = 0xe8c0;
static uint32_t registers[0x10000];
static std::vector<std::vector<uint32_t>> commands;
static std::vector<uint32_t> opaque_draw;
static void apply(uint32_t first, const uint32_t* values, uint32_t count) {
    assert(first <= 0x10000 - count);
    std::copy_n(values, count, registers + first);
}
namespace gx2 {
namespace resources {
bool valid(uint32_t ptr, uint32_t size) {
    return size && ptr >= base && uint64_t(ptr) + size <= base + bytes;
}
}
void emit(Op op, const uint32_t* p, uint32_t n) {
    if (op == OP_DRAW_STREAM) {
        opaque_draw.assign(p, p + n);
        return;
    }
    assert(op == OP_STREAM_CONTEXT);
    commands.emplace_back(p, p + n);
}
void set_reg(uint32_t reg, uint32_t value) { apply(reg, &value, 1); }
}
#include "../src/gx2/generic_streamout.inc"
#include "../src/gx2/generic_vertex_exports.inc"
#include "../src/hle/guest_preferences.inc"

static uint32_t call(PpcFunc fn, std::initializer_list<uint32_t> args = {}) {
    Cpu cpu{};
    std::copy(args.begin(), args.end(), cpu.r + 3);
    fn(&cpu);
    return cpu.r[3];
}
static void check_exports() {
    using namespace gx2;
    constexpr uint32_t fs = base + 0x1000, vs = fs + 0x100, data = fs + 0x200;
    constexpr uint32_t output = fs + 0x400, stream = fs + 0x800, ctx = fs + 0x900;
    st32(fs, 0x57574653);
    st32(fs + 4, 1);
    st32(fs + 16, (3u << 24) | (1 << 8) | 5);
    st32(fs + 20, 0);
    st32(fs + 24, 0x80d);
    st32(fs + 28, 0x01000405); // y, x, zero, one
    for (unsigned i = 0; i < 16; ++i) st32(data + 4 * i, 0x3f800000 + i);
    auto* program = reinterpret_cast<uint32_t*>(mem::ptr(vs));
    program[0] = 0;
    program[1] = 0x13 << 23; // CALL_FS
    program[2] = 1 << 15; // R1
    program[3] = (0x20 << 23) | (15 << 12) | 3;
    program[4] = 1 << 15;
    program[5] = (0x23 << 23) | (1 << 21) | (1 << 12);
    registers[mmSQ_PGM_START_VS] = vs >> 8;
    registers[mmSQ_PGM_START_VS + 1] = 3;
    registers[mmSQ_PGM_START_FS] = fs >> 8;
    registers[mmSQ_PGM_START_FS + 1] = 4;
    registers[mmSQ_VTX_SEMANTIC_0] = 5;
    auto* binding = registers + mmSQ_VTX_ATTRIBUTE_BLOCK_START + 7;
    binding[0] = data;
    binding[1] = 63;
    binding[2] = 8 << 11;
    auto* sink = registers + mmVGT_STRMOUT_BUFFER_SIZE_0;
    for (uint32_t slot : {0u, 3u}) {
        st32(stream + 4, 0);
        st32(stream + 0x10, slot ? 4 : 16);
        st32(stream + 0x14, slot ? 5 : 6);
        st32(stream + 0x18, output + slot * 256);
        st32(stream + 0x1c, ctx);
        call(imp_gx2_GX2RSetStreamOutBuffer, {slot, stream});
        sink[4 * slot + 1] = slot ? 1 : 4;
        sink[4 * slot + 3] = 0;
    }
    static unsigned invalidated = 0;
    auto dirty = +[](uint32_t p, uint32_t n) {
        assert((p == output && n == 48) || (p == output + 768 && n == 12));
        ++invalidated;
    };
    uint32_t written = 0;
    auto draw = [&] { return streamout::capture(registers, 4, 6, 1, 1, apply, dirty, written); };
    assert(draw() && written == 1 && invalidated == 2);
    // Both targets stop at the last complete triangle, not the last input.
    assert(sink[3] == 48 && sink[15] == 12);
    for (unsigned i = 0; i < 3; ++i) {
        const auto* out = reinterpret_cast<const uint32_t*>(mem::ptr(output + i * 16));
        assert(out[0] == 0x3f800003 + 2 * i && out[1] == out[0] - 1);
        assert(!out[2] && out[3] == 0x3f800000);
        assert(__builtin_bswap32(ld32(output + 768 + 4 * i)) == out[0]);
    }
    call(imp_gx2_GX2SaveStreamOutContext, {3, stream});
    streamout::execute(commands.back().data(), 3, registers, apply);
    assert(ld32(ctx) == 12);
    call(imp_gx2_GX2DrawStreamOut, {4, stream});
    assert(streamout::draw_count(opaque_draw.data(), 4, apply) == 3);
    assert(registers[0xa2cb] == 12 && registers[0xa2cc] == 1);
    assert(draw() && !written && invalidated == 2);
    assert(ld32(output + 48) == 0xa5a5a5a5 && ld32(output + 780) == 0xa5a5a5a5);
    sink[3] = sink[15] = 0;
    program[3] = 0x40 << 23; // unsupported ALU
    assert(!draw() && !written);
    program[3] = (0x20 << 23) | (15 << 12) | 3;
    binding[1] = 51; // last vertex runs out of bounds
    assert(!draw());
    binding[1] = 63;
    binding[0] = output; // input/output overlap
    assert(!draw());
    binding[0] = data;
    sink[14] = output >> 8; // two overlapping destinations
    assert(!draw());
    assert(!sink[3] && !sink[15] && invalidated == 2);
    sink[14] = (output + 768) >> 8;
    constexpr auto index = fs + 0xb00;
    for (unsigned type : {0u, 1u, 4u, 9u}) {
        const unsigned width = type == 0 || type == 4 ? 2 : 4;
        for (uint32_t i = 0; i < 3; ++i) {
            const uint32_t v = 4 - i;
            const uint32_t raw = type == 4 ? __builtin_bswap16(uint16_t(v)) :
                                 type == 9 ? __builtin_bswap32(v) : v;
            std::memcpy(mem::ptr(index + i * width), &raw, width);
        }
        assert(streamout::capture(registers, 4, 3, 0, 1, apply, dirty, written, index, type));
        assert(written == 1 && sink[3] == 48 && sink[15] == 12);
        assert(__builtin_bswap32(ld32(output)) == 0x3f800009);
        assert(__builtin_bswap32(ld32(output + 32)) == 0x3f800005);
        sink[3] = sink[15] = 0;
        std::memset(mem::ptr(index), 0xff, width);
        assert(!streamout::capture(registers, 4, 3, 0, 1, apply, dirty, written, index, type));
    }
    assert(!sink[3] && !sink[15] && invalidated == 10);
    // One point per instance, a nonzero first instance, and two instances
    // per attribute record. The base vertex does not affect an instance lane.
    st32(fs + 16, (3u << 24) | (1 << 16) | (1 << 8) | 5);
    st32(fs + 24, (2 << 16) | 0x80d);
    assert(streamout::capture(registers, 1, 1, 90, 3, apply, dirty, written, 0, 0, 1));
    assert(written == 3 && invalidated == 12);
    for (unsigned i = 0; i < 3; ++i)
        assert(__builtin_bswap32(ld32(output + 16 * i)) == 0x3f800003 + (i / 2) * 2);
    sink[3] = sink[15] = 0;
    assert(!streamout::capture(registers, 1, 1, 90, 3, apply, dirty, written, 0, 0, 7));
    assert(!streamout::capture(registers, 1, 1, 90, UINT32_MAX, apply, dirty, written));
    assert(!sink[3] && !sink[15] && invalidated == 12);

    st32(fs + 16, (3u << 24) | (1 << 8) | 5);
    st32(fs + 24, 0x80d);
    assert(streamout::capture(registers, 1, 1, 2, 3, apply, dirty, written));
    for (unsigned i = 0; i < 3; ++i)
        assert(__builtin_bswap32(ld32(output + 16 * i)) == 0x3f800005);
    sink[3] = sink[15] = 0;
    binding[2] = 2 << 11;
    const uint8_t input[] = {0x80, 0x7f, 0xff, 0, 0x80, 0x7f};
    std::memcpy(mem::ptr(data), input, sizeof input);
    for (unsigned flags : {0u, 0x100u, 0x200u, 0x300u}) {
        st32(fs + 24, flags | 4); // two 8-bit components
        binding[1] = 4;
        assert(!streamout::capture(registers, 4, 3, 0, 1, apply, dirty, written));
        assert(!sink[3] && !sink[15]);
        binding[1] = 5;
        assert(streamout::capture(registers, 4, 3, 0, 1, apply, dirty, written));
        const auto* out = reinterpret_cast<const uint32_t*>(mem::ptr(output));
        if (flags & 0x100) {
            assert(out[0] == 127 && out[1] == (flags & 0x200 ? 0xffffff80u : 128u));
            assert(out[2] == 0 && out[3] == 1);
        } else {
            float pair[2];
            std::memcpy(pair, out, sizeof pair);
            assert(pair[0] == (flags & 0x200 ? 1.f : 127.f / 255.f));
            assert(pair[1] == (flags & 0x200 ? -1.f : 128.f / 255.f));
            assert(out[2] == 0 && out[3] == 0x3f800000);
        }
        sink[3] = sink[15] = 0;
    }
}
int main() {
    auto* data = mem::ptr(base);
#ifdef _WIN32
    assert(VirtualAlloc(data, bytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE) == data);
#else
    assert(mmap(data, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) == data);
#endif
    std::memset(data, 0xa5, bytes);
    constexpr uint32_t ptr = base + 64, ctx = base + 192, vertex = base + 512;
    using namespace gx2;
    st32(ptr, 256);
    st32(ptr + 4, vertex);
    st32(ptr + 0x1c, ctx);
    call(imp_gx2_GX2SetStreamOutBuffer, {0, ptr});
    assert(registers[mmVGT_STRMOUT_BUFFER_SIZE_0] == 64);
    assert(registers[mmVGT_STRMOUT_BUFFER_BASE_0] == vertex >> 8);
    st32(ptr + 4, 0);
    st32(ptr + 0x10, 48);
    st32(ptr + 0x14, 8);
    st32(ptr + 0x18, vertex + 256);
    call(imp_gx2_GX2RSetStreamOutBuffer, {3, ptr});
    assert(registers[mmVGT_STRMOUT_BUFFER_SIZE_0 + 12] == 96);
    assert(registers[mmVGT_STRMOUT_BUFFER_BASE_0 + 12] == (vertex + 256) >> 8);
    st32(ptr + 0x10, 0x20000020);
    call(imp_gx2_GX2SetStreamOutBuffer, {3, ptr});
    assert(registers[mmVGT_STRMOUT_BUFFER_SIZE_0 + 12] == 96);
    // Record a load, a reset on a different stream, and a save to a new address.
    call(imp_gx2_GX2SetStreamOutContext, {3, ptr, 0});
    call(imp_gx2_GX2SetStreamOutContext, {0, ptr, 1});
    st32(ptr + 0x1c, ctx + 4);
    call(imp_gx2_GX2SaveStreamOutContext, {3, ptr});
    call(imp_gx2_GX2SetStreamOutContext, {0, ptr, 3});
    call(imp_gx2_GX2SaveStreamOutContext, {4, ptr});
    call(imp_gx2_GX2SaveStreamOutContext, {2, base + bytes - 4});
    st32(ptr + 0x1c, ctx + 1);
    call(imp_gx2_GX2SaveStreamOutContext, {2, ptr});
    assert(commands.size() == 3 && ld32(ctx + 4) == 0xa5a5a5a5);
    for (auto offset : {64u, 32u}) {
        registers[mmVGT_STRMOUT_BUFFER_OFFSET_0] = 77;
        st32(ctx, offset);
        for (auto& cmd : commands) streamout::execute(cmd.data(), cmd.size(), registers, apply);
        assert(registers[mmVGT_STRMOUT_BUFFER_OFFSET_0] == 0);
        assert(registers[mmVGT_STRMOUT_BUFFER_OFFSET_0 + 12] == offset);
        assert(ld32(ctx + 4) == offset && ld32(ctx + 8) == 0xa5a5a5a5);
    }
    const uint32_t invalid[][3] = {{0, 2, 0}, {4, 2, ctx}, {0, 4, ctx}, {3, 2, ctx + 1}};
    for (auto& cmd : invalid) streamout::execute(cmd, 3, registers, apply);
    streamout::execute(nullptr, 0, registers, apply);
    assert(ld32(ctx) == 32 && ld32(ctx + 4) == 32 && ld32(vertex) == 0xa5a5a5a5);
    call(imp_gx2_GX2SetStreamOutContext, {0, 192, 2});
    assert(commands.size() == 4);
    streamout::execute(commands.back().data(), 3, registers, apply);
    assert(registers[mmVGT_STRMOUT_BUFFER_OFFSET_0] == 192);
    call(imp_gx2_GX2SetStreamOutContext, {0, 260, 2});
    streamout::execute(commands.back().data(), 3, registers, apply);
    assert(registers[mmVGT_STRMOUT_BUFFER_OFFSET_0] == 192);
    st32(ptr + 0x1c, ctx);
    st32(ptr + 0x10, 16);
    call(imp_gx2_GX2DrawStreamOut, {4, ptr});
    assert(opaque_draw.size() == 4 && opaque_draw[0] == 4);
    assert(streamout::draw_count(opaque_draw.data(), 4) == 2);
    st32(ctx, 128);
    assert(streamout::draw_count(opaque_draw.data(), 4) == 8);
    st32(ctx, 132);
    assert(!streamout::draw_count(opaque_draw.data(), 4));
    st32(ptr + 4, vertex);
    st32(ptr + 8, 8);
    st32(ctx, 32);
    call(imp_gx2_GX2DrawStreamOut, {4, ptr});
    assert(streamout::draw_count(opaque_draw.data(), 4) == 4);
    opaque_draw[1] = UINT32_MAX;
    assert(!streamout::draw_count(opaque_draw.data(), 4));

    check_exports();
    for (auto allowed : {0u, 1u}) {
        call(imp_coreinit_OSSetScreenCapturePermission, {allowed});
        assert(call(imp_coreinit_OSGetScreenCapturePermission) == allowed);
    }
    call(imp_padscore_WPADRegisterAllocator, {0xffffffff, 3});
    for (auto fn : {imp_nn_acp_ACPMiiWrap, imp_nn_acp_ACPMiiUnwrap}) {
        assert(call(fn, {ctx, vertex, 96}) == uint32_t(-1800));
        assert(call(fn, {0xffffffff, 0, 0xffffffff}) == uint32_t(-1800));
        assert(ld32(ctx) == 32 && ld32(vertex) == 0xa5a5a5a5);
    }
}
