// Use synthetic guest memory and the address library's independent scalar
// coordinate function to exercise the production deko upload decoder.
#include "gfx/texture_levels.h"
#include <cassert>

namespace mem {
std::vector<uint8_t> region(4 << 20);
uint8_t* ptr(uint32_t address) { assert(address); return &region.at(address); }
}
void cemu_shim_log(const std::string&) {}
#define LOG(...) ((void)0)
enum class Convert { NONE, RGBA8_DEPTH, D24_R32F };
struct FormatInfo {
    uint32_t bytesPerBlock, hostBytesPerBlock;
    bool compressed;
    Convert convert = Convert::NONE;
};
void convert_row(Convert, const uint8_t*, uint8_t*, uint32_t) { assert(false); }
struct GuestLayout;
struct SurfaceDesc {
    uint32_t addr = 0x10000, mipAddr = 0x200000, width = 512, height = 512;
    uint32_t slices = 1, pitch = 0, mips = 2, format = 0, dim = 1, tileMode = 4, swizzle = 0;
};
struct Surface : SurfaceDesc {
    FormatInfo fmt{};
    bool isDepth = false;
    std::shared_ptr<GuestLayout> guest;
};
#include "texture_methods.inc"

using F = Latte::E_GX2SURFFMT;
using T = Latte::E_HWTILEMODE;
void exercise(F format, uint32_t bytes, uint32_t selector, bool tiny) {
    Surface s;
    s.format = uint32_t(format);
    s.fmt = {bytes, bytes, bytes != 4};
    s.swizzle = ((selector + 3) & 7) << 8; // independently tagged base and mip pointers
    if (tiny) s.width = s.height = 16;
    s.mipAddr |= selector << 8;
    auto& g = layout(&s);
    for (uint32_t l = 0; l <= 1; ++l) {
        const auto& info = g.info[l];
        const auto tm = T(info.hwTileMode);
        const bool macro = Latte::TM_IsMacroTiled(tm);
        assert(!l || macro != tiny);
        // A non-macro mip pointer may contain actual address bits at 8..10.
        const uint32_t expectedAddr = l ? (macro ? 0x200000 : s.mipAddr) : s.addr;
        const uint32_t tag = l ? (macro ? selector << 8 : 0) : s.swizzle;
        assert(g.levels[l].address == expectedAddr && g.levels[l].swizzle == tag);
        const auto lg = level_geom(&s, l);
        std::vector<uint8_t> truth(lg.bytes), result(lg.bytes);
        for (uint32_t y = 0; y < lg.bh; ++y) {
            for (uint32_t x = 0; x < lg.bw; ++x) {
                uint32_t offset = macro
                    ? LatteAddrLib::ComputeSurfaceAddrFromCoordMacroTiled(x, y, 0, 0, bytes * 8, info.pitch,
                        info.height, 1, tm, false, (tag >> 8) & 1, tag >> 9)
                    : LatteAddrLib::ComputeSurfaceAddrFromCoordMicroTiled(x, y, 0, bytes * 8, info.pitch,
                        info.height, tm, false);
                assert(offset + bytes <= info.surfSize);
                size_t i = size_t(y) * lg.rowBytes + x * bytes;
                for (uint32_t n = 0; n < bytes; ++n)
                    truth[i+n] = uint8_t(x * 13 + y * 31 + (x >> 7) + (y >> 7) + n);
                memcpy(mem::ptr(expectedAddr + offset), truth.data() + i, bytes);
            }
        }
        decode_level(&s, l, result.data());
        assert(result == truth);
        if (l == 1) {
            Surface partial = s;
            partial.addr = 0;
            partial.guest.reset();
            auto& g2 = layout(&partial);
            assert(!g2.levels[0].address && g2.levels[1].address == expectedAddr);
            std::fill(result.begin(), result.end(), 0);
            decode_level(&partial, l, result.data());
            assert(result == truth);
            auto before = sparse_hash(&partial);
            *mem::ptr(expectedAddr) ^= 1;
            assert(sparse_hash(&partial) != before);
        }
    }

    SurfaceDesc next = s;
    assert(same_upload_layout(&s, next));
    next.mipAddr ^= 0x200;
    assert(!same_upload_layout(&s, next));
    next = s;
    next.swizzle ^= 0x100;
    assert(!same_upload_layout(&s, next));
    next = s;
    ++next.pitch;
    assert(!same_upload_layout(&s, next));
}

int main() {
    uint32_t missing[3]{0, 0, 0x13572468}, adjusted[3]{};
    gfx::texture_levels::resident_sampler(missing, adjusted);
    assert(!missing[0] && !missing[1] && adjusted[2] == missing[2]);
    assert((adjusted[0] >> 17 & 3) == 1 && (adjusted[1] & 1023) == 64 && (adjusted[1] >> 10 & 1023) == 64);
    uint32_t filtered[3]{2 << 17, 128 | (320 << 10), 123};
    gfx::texture_levels::resident_sampler(filtered, adjusted);
    assert(!memcmp(filtered, adjusted, sizeof filtered));
    for (uint32_t selector = 0; selector < 8; ++selector)
        for (bool small : {false, true}) {
            exercise(F::R8_G8_B8_A8_UNORM, 4, selector, small);
            exercise(F::BC1_UNORM, 8, selector, small);
            exercise(F::BC3_UNORM, 16, selector, small);
        }
    assert(g_fastDetile ? g_fastLevels != 0 : g_slowLevels != 0);
}
