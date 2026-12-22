#pragma once
// SQ texture bounds are inclusive. LOD and layer indices in the shader are
// relative to the selected view, including reads of a rendered mip chain.
#include <algorithm>
#include <cstdint>
#include <cstring>
#include "Cafe/HW/Latte/ISA/LatteReg.h"

namespace gfx::texture_views {
struct Range {
    uint32_t first = 0, last = 0, baseLayer = 0, lastLayer = 0;

    // Bits 0..15 remain available for the component selectors and image type.
    uint64_t key() const {
        return (uint64_t(first) << 16) | (uint64_t(last) << 20) |
               (uint64_t(baseLayer) << 24) | (uint64_t(lastLayer) << 40);
    }

    bool whole(uint32_t mips, uint32_t layers) const {
        return first == 0 && last + 1 == mips && !baseLayer && lastLayer + 1 == layers;
    }

    template<class View>
    void apply(View& v, uint32_t mips, uint32_t layers) const {
        if (first || last + 1 != mips) {
            v.mipLevelOffset = uint8_t(first);
            v.mipLevelCount = uint8_t(last - first + 1);
        }
        if (baseLayer || lastLayer + 1 != layers) {
            v.layerOffset = uint16_t(baseLayer);
            v.layerCount = uint16_t(lastLayer - baseLayer + 1);
        }
    }
};

inline bool multisampled(Latte::E_DIM dim) {
    return dim == Latte::E_DIM::DIM_2D_MSAA || dim == Latte::E_DIM::DIM_2D_ARRAY_MSAA;
}

inline Range select(const uint32_t* words, uint32_t mips, uint32_t layers) {
    Latte::LATTE_SQ_TEX_RESOURCE_WORD0_N w0;
    Latte::LATTE_SQ_TEX_RESOURCE_WORD4_N w4;
    Latte::LATTE_SQ_TEX_RESOURCE_WORD5_N w5;
    std::memcpy(static_cast<void*>(&w0), words, 4);
    std::memcpy(static_cast<void*>(&w4), words + 4, 4);
    std::memcpy(static_cast<void*>(&w5), words + 5, 4);
    Range r;
    const auto dim = w0.get_DIM();
    // LAST_LEVEL encodes the sample count on multisampled resources.
    if (mips > 1 && !multisampled(dim)) {
        r.first = std::min<uint32_t>(w4.get_BASE_LEVEL(), mips - 1);
        r.last = std::clamp<uint32_t>(w5.get_LAST_LEVEL(), r.first, mips - 1);
    }
    if (layers > 1) {
        r.lastLayer = layers - 1;
        if (dim == Latte::E_DIM::DIM_1D_ARRAY || dim == Latte::E_DIM::DIM_2D_ARRAY ||
            dim == Latte::E_DIM::DIM_2D_ARRAY_MSAA) {
            r.baseLayer = std::min<uint32_t>(w5.get_BASE_ARRAY(), layers - 1);
            r.lastLayer = std::clamp<uint32_t>(w5.get_LAST_ARRAY(), r.baseLayer, layers - 1);
        } else if (dim == Latte::E_DIM::DIM_CUBEMAP && layers % 6 == 0) {
            // GX2 numbers faces. A cube view must cover complete six-face groups.
            const uint32_t first = w5.get_BASE_ARRAY(), end = w5.get_LAST_ARRAY() + 1;
            if (first < end && end <= layers && !(first % 6) && !(end % 6)) {
                r.baseLayer = first;
                r.lastLayer = end - 1;
            }
        }
    }
    return r;
}
} // namespace gfx::texture_views
