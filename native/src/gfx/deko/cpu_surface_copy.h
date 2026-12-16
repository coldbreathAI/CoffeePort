// Guest-to-guest GX2 copies. This path also runs when both surfaces are CPU
// resources. It only changes the layout, preserving all component bits.
#pragma once

#include <cstring>
#include <vector>

#include "gx2_surface_calc.h"
#include "dk_surfaces.h"
#include "runtime.h"

namespace gfxdk::cpu_copy {
inline FormatInfo guest_format(const GX2Surface& surface) {
    // Latte's format bit 0x800 means floating point, including RGBA32F (0x823).
    // Only the usage flags distinguish R32_FLOAT from D32_FLOAT, for example.
    constexpr uint32_t kDepthBuffer = 1u << 2;
    const auto fmt = uint32_t(surface.format.value());
    // X24_8_32_FLOAT has just the packed depth/stencil layout, even if the
    // guest only marks it for sampling (R32_X8_FLOAT).
    const bool depth = (surface.resFlag & kDepthBuffer) || (fmt & 0x3f) == 0x1c;
    return format_info(fmt, depth);
}

inline uint32_t element_offset(const LatteAddrLib::AddrSurfaceInfo_OUT& info, Latte::E_HWTILEMODE tm, uint32_t x, uint32_t y,
                        uint32_t slice, uint32_t bpp, LatteAddrLib::CachedSurfaceAddrInfo* ci, bool depth) {
    if (tm == Latte::E_HWTILEMODE::TM_LINEAR_GENERAL || tm == Latte::E_HWTILEMODE::TM_LINEAR_ALIGNED)
        return LatteAddrLib::ComputeSurfaceAddrFromCoordLinear(x, y, slice, 0, bpp, info.pitch, info.height, info.depth);
    if (!Latte::TM_IsMacroTiled(tm))
        return LatteAddrLib::ComputeSurfaceAddrFromCoordMicroTiled(x, y, slice, bpp, info.pitch, info.height, tm, depth);
    return LatteAddrLib::ComputeSurfaceAddrFromCoordMacroTiledCached(x, y, ci);
}

inline bool copy_texels(GX2Surface* s, const uint8_t* src, uint32_t srcMip, uint32_t srcSlice,
                        GX2Surface* d, uint8_t* dst, uint32_t dstMip, uint32_t dstSlice,
                        uint32_t cw, uint32_t ch, uint32_t sx = 0, uint32_t sy = 0,
                        uint32_t dx = 0, uint32_t dy = 0) {
    const auto sf = guest_format(*s);
    const auto df = guest_format(*d);
    if (sf.image == DkImageFormat_None || df.image == DkImageFormat_None || sf.bytesPerBlock != df.bytesPerBlock ||
        sf.compressed != df.compressed) {
        LOG("[dk] unsupported CPU GX2CopySurface format layout (0x%X -> 0x%X)", uint32_t(s->format.value()),
            uint32_t(d->format.value()));
        return false;
    }
    LatteAddrLib::AddrSurfaceInfo_OUT si{}, di{};
    gx2calc::CalculateSurfaceInfo(s, srcMip, &si);
    gx2calc::CalculateSurfaceInfo(d, dstMip, &di);
    if (srcSlice >= si.depth || dstSlice >= di.depth) return false;
    auto stm = static_cast<Latte::E_HWTILEMODE>(si.hwTileMode), dtm = static_cast<Latte::E_HWTILEMODE>(di.hwTileMode);
    uint32_t bpp = sf.bytesPerBlock * 8, bw = sf.compressed ? (cw + 3) / 4 : cw, bh = sf.compressed ? (ch + 3) / 4 : ch;
    if (sf.compressed) {
        if ((sx | sy | dx | dy) & 3) return false;
        sx /= 4; sy /= 4; dx /= 4; dy /= 4;
    }
    if (!bw || !bh || uint64_t(sx) + bw > si.pitch || uint64_t(dx) + bw > di.pitch ||
        uint64_t(sy) + bh > si.height || uint64_t(dy) + bh > di.height) return false;
    uint32_t sswz = s->swizzle, dswz = d->swizzle;
    bool sdepth = sf.depth || sf.convert == Convert::D24_R32F, ddepth = df.depth || df.convert == Convert::D24_R32F;
    LatteAddrLib::CachedSurfaceAddrInfo sci{}, dci{};
    if (Latte::TM_IsMacroTiled(stm))
        LatteAddrLib::SetupCachedSurfaceAddrInfo(&sci, srcSlice, 0, bpp, si.pitch, si.height, si.depth, 1, stm, sdepth,
                                                 (sswz >> 8) & 1, (sswz >> 9) & 3);
    if (Latte::TM_IsMacroTiled(dtm))
        LatteAddrLib::SetupCachedSurfaceAddrInfo(&dci, dstSlice, 0, bpp, di.pitch, di.height, di.depth, 1, dtm, ddepth,
                                                 (dswz >> 8) & 1, (dswz >> 9) & 3);
    std::vector<uint8_t> rows(size_t(bw) * bh * sf.bytesPerBlock);
    for (uint32_t y = 0; y < bh; ++y)
        for (uint32_t x = 0; x < bw; ++x)
            memcpy(rows.data() + (size_t(y) * bw + x) * sf.bytesPerBlock,
                   src + element_offset(si, stm, sx + x, sy + y, srcSlice, bpp, &sci, sdepth), sf.bytesPerBlock);
    for (uint32_t y = 0; y < bh; ++y)
        for (uint32_t x = 0; x < bw; ++x)
            memcpy(dst + element_offset(di, dtm, dx + x, dy + y, dstSlice, bpp, &dci, ddepth),
                   rows.data() + (size_t(y) * bw + x) * sf.bytesPerBlock, sf.bytesPerBlock);
    return true;
}
}  // namespace gfxdk::cpu_copy
