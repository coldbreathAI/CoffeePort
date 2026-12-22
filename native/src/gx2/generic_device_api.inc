// SPDX-License-Identifier: MPL-2.0
// Guest-visible GX2 properties. Reference enums and signatures: Decaf
// gx2_enum.h, gx2_format.cpp, gx2_state.cpp, gx2_display.h and Cemu
// GX2_Resource.cpp. GX2Surface layout follows WUT gx2/surface.h.
namespace gx2::device {
static uint32_t attribute_bits(uint32_t format) {
    // GX2AttribFormatType, independent of signedness and conversion flags.
    const uint32_t type = format & 31;
    if (type <= 1) return 8;
    if (type <= 4) return 16;
    if (type <= 11) return 32;
    if (type <= 15) return 64;
    if (type <= 17) return 96;
    if (type <= 19) return 128;
    return 0;
}

static uint32_t uses(uint32_t format) {
    // Surface capabilities are indexed by the six-bit Latte data format.
    // These are Cafe usage flags, separate from host pixel format support.
    constexpr uint32_t texture = 1, color = 2, depth = 4, scan = 8;
    const auto type = format & 63;
    switch (type) {
    case 5: case 14: return texture | color | depth;
    case 17: case 28: return texture | depth;
    case 8: case 25: case 26: case 27: return texture | color | scan;
    case 1: case 6: case 7: case 10: case 11: case 12: case 13: case 15:
    case 16: case 19: case 22: case 29: case 30: case 31: case 32: case 34: case 35:
        return texture | color;
    default: return type == 2 || type == 9 || (type >= 39 && type <= 53) ? texture : 0;
    }
}

static bool surface_exists(uint32_t ptr) {
    if ((ptr & 3) || !resources::valid(ptr, 0x74)) return false;
    constexpr uint32_t cpu_gpu_access = 15u << 11;
    return (ld32(ptr + 0x1c) & cpu_gpu_access) &&
           resources::valid(ld32(ptr + 0x24), ld32(ptr + 0x20));
}

// A is the ordinary scan output (Decaf gx2_display.cpp). Track secondary
// scan data separately. Never manufacture a B result from a mono A frame.
static void gamma(Cpu* c, bool secondary = false) {
    const uint32_t target = arg(c, 0), out = arg(c, 1);
    if ((target != 1 && target != 4) || (out & 3) || !resources::guest_range(out, 4)) {
        ret(c, 0);
        return;
    }
    const float value = display::last_gamma[(target == 4 ? 2 : 0) + secondary].load();
    if (!(value > 0) || !std::isfinite(value)) { ret(c, 0); return; }
    stf32(out, value);
    ret(c, 1);
}
} // namespace gx2::device

HLE(gx2, GX2GetAttribFormatBits) { ret(c, gx2::device::attribute_bits(arg(c, 0))); }
HLE(gx2, GX2CheckSurfaceUseVsFormat) { ret(c, (arg(c, 0) & gx2::device::uses(arg(c, 1))) != 0); }
HLE(gx2, GX2RSurfaceExists) { ret(c, gx2::device::surface_exists(arg(c, 0))); }
HLE(gx2, GX2GetLastFrameGamma) { gx2::device::gamma(c); }
HLE(gx2, GX2GetLastFrameGammaA) { gx2::device::gamma(c); }
HLE(gx2, GX2GetLastFrameGammaB) { gx2::device::gamma(c, true); }
HLE(gx2, GX2IsVideoOutReady) {
    ret(c, gx2::display::main_core.load() != UINT32_MAX);
}
HLE(gx2, GX2GetGPUTimeout) { ret(c, gx2::display::timeout_ms.load()); }
HLE(gx2, GX2SetGPUTimeout) { gx2::display::timeout_ms = arg(c, 0); }
// WUT gx2/state.h declares one opaque argument. As in Cemu GX2_Misc.cpp,
// finish submitted draws without resetting the host graphics device. A
// completed drain releases the local hang indication, preserving user limits.
HLE(gx2, GX2ResetGPU) {
    if (gx2::recording_display_list() || gx2::display::stopping.load()) return;
    auto previous = gx2::display::misc[0].load();
    capture_draw_done(c);
    if (previous && !gx2::display::stopping.load())
        gx2::display::misc[0].compare_exchange_strong(previous, 0);
}
HLE(gx2, GX2GetMiscParam) {
    const uint32_t key = arg(c, 0);
    ret(c, key < 4 ? gx2::display::misc[key].load() : UINT32_MAX);
}
HLE(gx2, GX2SetMiscParam) {
    const uint32_t key = arg(c, 0), value = arg(c, 1);
    const bool accepted = key < 4 && (key != 1 || value <= 2);
    if (accepted) gx2::display::misc[key] = value;
    ret(c, accepted);
}

// Decaf gx2_displaylist.cpp and WUT gx2/shaders.h. A display-list offset
// identifies the start of a shader binding packet in native or PM4 encoding.
// Only patch a matching program register,
// never a payload word in another command or the adjacent shader length.
HLE(gx2, GX2PatchDisplayList) {
    using namespace gx2;
    const uint32_t list = arg(c, 0), kind = arg(c, 1), offset = arg(c, 2), shader = arg(c, 3);
    if (((list | offset | shader) & 3) || offset > (16u << 20) - 12 ||
        !resources::guest_range(list, offset + 12)) return;
    struct Layout { uint32_t reg, program, fallback, size; };
    const Layout stages[] = {
        {mmSQ_PGM_START_FS, 0x0c, 0, 0x20},
        {mmSQ_PGM_START_VS, 0xd4, 0x124, 0x134},
        {mmSQ_PGM_START_VS, 0x58, 0xb0, 0xb0},
        {mmSQ_PGM_START_GS, 0x50, 0xa0, 0xb0},
        {mmSQ_PGM_START_PS, 0xa8, 0xd8, 0xe8},
    };
    if (kind < 1 || kind > 5) return;
    const auto& layout = stages[kind - 1];
    if (!resources::guest_range(shader, layout.size)) return;
    const auto* words = reinterpret_cast<const uint32_t*>(mem::ptr(list + offset));
    const uint32_t op = words[0] & 255, n = words[0] >> 8;
    const auto context = packets::context(words, ((16u << 20) - offset) / 4);
    if (context.count) {
        if (!resources::guest_range(list + offset, (context.count + 2) * 4)) return;
    } else if ((op != OP_SET_REGS && op != OP_SET_REG_PAIRS) || n < 2 ||
               (op == OP_SET_REG_PAIRS && (n & 1)) ||
               n >= ((16u << 20) - offset) / 4 ||
               !resources::guest_range(list + offset, (n + 1) * 4)) return;
    const auto reg = context.count ? context.first : words[1];
    if (reg != layout.reg && !(kind == 2 && reg == mmSQ_PGM_START_ES)) return;
    uint32_t addr = ld32(shader + layout.program);
    uint64_t size = ld32(shader + layout.program - 4);
    if (!addr && layout.fallback) {
        // Decaf's geometry descriptor includes a second GX2R buffer at
        // 0xb0. Shorter descriptors must not borrow a neighbouring pointer.
        if (!resources::guest_range(shader, layout.fallback + 16) ||
            (kind == 3 && !(ld32(shader + layout.fallback) & (1u << 7)))) return;
        const auto buffer = shader + layout.fallback;
        size = uint64_t(ld32(buffer + 4)) * ld32(buffer + 8);
        addr = ld32(buffer + 12);
    }
    if ((addr & 255) || size > UINT32_MAX || !resources::guest_range(addr, uint32_t(size))) return;
    const auto encoded = addr >> 8;
    if (context.count) st32(list + offset + 8, encoded);
    else std::memcpy(mem::ptr(list + offset + 8), &encoded, 4);
}
