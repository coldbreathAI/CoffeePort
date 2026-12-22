#pragma once
// Render targets and sampled images share guest storage. Macro-tiled addresses
// carry a bank/pipe selection, whereas a small, linear mip uses those same bits
// as part of its byte address.
#include <algorithm>
#include <cstdint>
#include "Cafe/OS/libs/gx2/GX2_Surface.h"

namespace gx2::target_views {
inline uint32_t extent(uint32_t size, uint32_t mip) {
    return mip < 32 ? std::max(size >> mip, 1u) : 1;
}

inline uint32_t layers(const GX2Surface& s, uint32_t mip) {
    switch (s.dim.value()) {
    case Latte::E_DIM::DIM_3D: return extent(s.depth, mip);
    case Latte::E_DIM::DIM_1D_ARRAY:
    case Latte::E_DIM::DIM_2D_ARRAY:
    case Latte::E_DIM::DIM_2D_ARRAY_MSAA:
    case Latte::E_DIM::DIM_CUBEMAP: return std::max<uint32_t>(s.depth, 1);
    default: return 1;
    }
}

inline uint32_t storage(const GX2Surface& s, uint32_t mip) {
    if (!mip) return s.imagePtr;
    if (mip > 13 || mip >= s.numLevels || !s.mipPtr) return 0;
    // Offset zero records the distance from image to chain, not from mipPtr.
    const uint32_t offset = mip == 1 ? 0u : uint32_t(s.mipOffset[mip - 1]);
    if ((s.mipSize && offset >= s.mipSize) || offset > UINT32_MAX - uint32_t(s.mipPtr)) return 0;
    return s.mipPtr + offset;
}

inline uint32_t color_base(const GX2Surface& s, uint32_t mip) {
    const uint32_t base = storage(s, mip), swizzle = s.swizzle;
    if (base && Latte::TM_IsMacroTiled(s.tileMode) && mip < ((swizzle >> 16) & 0xff))
        return base ^ (swizzle & 0x700);
    return base;
}

template<class Desc>
inline void decode_color(Desc& d, uint32_t encoded) {
    // TM_LINEAR_SPECIAL (16) exists in GX2Surface but not in hardware words.
    const bool macro = d.tileMode >= 4 && d.tileMode <= 15;
    d.swizzle = macro ? (encoded & 0x700) : 0;
    d.addr = encoded & ~d.swizzle;
}
} // namespace gx2::target_views
