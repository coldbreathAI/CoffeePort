// SPDX-License-Identifier: MPL-2.0
// Latte buffer state and context exchange. All offsets are byte offsets.
// Register values are queued at bind time. Context memory is read on replay.
namespace gx2::streamout {
// Save is a private command operation. Preserve its number on list replay.
enum Action : uint32_t { Load = 0, Reset = 1, Save = 2, FromOffset = 3 };

static bool writable(uint32_t addr, uint32_t bytes) {
    return addr >= mem::kMem2Start && resources::valid(addr, bytes) &&
        (uint64_t(addr) + bytes <= mem::kHostStart || addr >= mem::kRuntimeEnd);
}

static bool descriptor(uint32_t index, uint32_t ptr) {
    return index < 4 && !(ptr & 3) && resources::valid(ptr, 0x20);
}

struct Stream {
    uint32_t data, size, stride;
};
static Stream read(uint32_t index, uint32_t ptr) {
    if (!descriptor(index, ptr)) return {};
    uint32_t data = ld32(ptr + 4);
    uint32_t stride = ld32(ptr + 8);
    uint64_t size = ld32(ptr);
    if (!data) {
        // Embedded GX2RBuffer starts at 0x0c, followed by the context pointer.
        data = ld32(ptr + 0x18);
        stride = ld32(ptr + 0x10);
        size = uint64_t(stride) * ld32(ptr + 0x14);
    }
    if (size < 4 || size > UINT32_MAX || (size & 3) || (data & 255) ||
        !writable(data, uint32_t(size))) return {};
    return {data, uint32_t(size), stride};
}

static void bind(uint32_t index, uint32_t ptr) {
    const auto stream = read(index, ptr);
    if (!stream.data) return;
    set_reg(mmVGT_STRMOUT_BUFFER_SIZE_0 + index * 4, stream.size >> 2);
    set_reg(mmVGT_STRMOUT_BUFFER_BASE_0 + index * 4, stream.data >> 8);
}

// Decaf gx2_draw.cpp and vulkan_draw.cpp. Read the actual byte count at
// execution time. Never infer emitted vertices from the original draw size.
static bool supported_mode(uint32_t mode) {
    return (mode >= 1 && mode <= 6) || (mode >= 10 && mode <= 13) || (mode >= 17 && mode <= 20);
}
static uint32_t draw_count(const uint32_t* p, uint32_t n,
                           void (*apply)(uint32_t, const uint32_t*, uint32_t) = nullptr) {
    if (n != 4 || !supported_mode(p[0]) || (p[1] & 3) || !writable(p[1], 4) ||
        !p[2] || (p[2] & 3) || p[3] > mem::kMem2End - mem::kMem2Start) return 0;
    const uint32_t bytes = ld32(p[1]);
    if (bytes > p[3] || (bytes & 3)) return 0;
    if (apply) {
        const uint32_t opaque[] = {bytes, p[2] >> 2};
        apply(mmVGT_STRMOUT_DRAW_OPAQUE_BUFFER_FILLED_SIZE, opaque, 2);
    }
    return bytes / p[2];
}

static void context(uint32_t index, uint32_t ptr, uint32_t action) {
    if (!descriptor(index, ptr) || action > Save) return;
    const uint32_t addr = action == Reset ? 0u : ld32(ptr + 0x1c);
    if (action != Reset && ((addr & 3) || !writable(addr, 4))) return;
    emit(OP_STREAM_CONTEXT, {index, action, addr});
}

// Display lists are guest memory, so validate again at execution time.
static void execute(const uint32_t* p, uint32_t n, const uint32_t* regs,
                    void (*apply)(uint32_t, const uint32_t*, uint32_t)) {
    if (n != 3 || p[0] >= 4 || p[1] > FromOffset) return;
    const uint32_t reg = mmVGT_STRMOUT_BUFFER_OFFSET_0 + 4 * p[0];
    const uint32_t addr = p[2];
    if (p[1] == FromOffset) {
        if (!(addr & 3) && addr <= regs[mmVGT_STRMOUT_BUFFER_SIZE_0 + 4 * p[0]] * uint64_t(4))
            apply(reg, &addr, 1);
        return;
    }
    if (p[1] != Reset && ((addr & 3) || !writable(addr, 4))) return;
    if (p[1] == Save) {
        st32(addr, regs[reg]);
    } else {
        const uint32_t value = p[1] == Load ? ld32(addr) : 0u;
        if (value & 3) return;
        apply(reg, &value, 1);
    }
}
} // namespace gx2::streamout

HLE(gx2, GX2SetStreamOutBuffer) { gx2::streamout::bind(arg(c, 0), arg(c, 1)); }
HLE(gx2, GX2RSetStreamOutBuffer) { gx2::streamout::bind(arg(c, 0), arg(c, 1)); }
HLE(gx2, GX2SetStreamOutContext) {
    // Cafe mode 2 carries a byte offset in the pointer argument.
    if (arg(c, 2) == 2 && arg(c, 0) < 4 && !(arg(c, 1) & 3)) {
        gx2::emit(gx2::OP_STREAM_CONTEXT, {arg(c, 0), gx2::streamout::FromOffset, arg(c, 1)});
        return;
    }
    if (arg(c, 2) <= gx2::streamout::Reset)
        gx2::streamout::context(arg(c, 0), arg(c, 1), arg(c, 2));
}
HLE(gx2, GX2SaveStreamOutContext) {
    gx2::streamout::context(arg(c, 0), arg(c, 1), gx2::streamout::Save);
}
HLE(gx2, GX2DrawStreamOut) {
    const uint32_t mode = arg(c, 0), ptr = arg(c, 1);
    const auto stream = gx2::streamout::read(0, ptr);
    if (!gx2::streamout::supported_mode(mode) || !stream.data || !stream.stride || (stream.stride & 3)) return;
    const uint32_t ctx = ld32(ptr + 0x1c);
    if ((ctx & 3) || !gx2::streamout::writable(ctx, 4)) return;
    gx2::emit(gx2::OP_DRAW_STREAM, {mode, ctx, stream.stride, stream.size});
}
