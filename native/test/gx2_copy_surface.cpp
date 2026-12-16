// Exercise the exact CPU path used by deko, with Cemu's GX2 layout functions.
#include "gfx/deko/cpu_surface_copy.h"
#include "gfx/deko/guest_upload.h"

#include <cassert>
#include <cstdio>

namespace {
using F = Latte::E_GX2SURFFMT;
using T = Latte::E_GX2TILEMODE;
using gfxdk::cpu_copy::copy_texels;
using gfxdk::cpu_copy::guest_format;
unsigned logged = 0;

GX2Surface surface(F format, T mode, unsigned usage = 1, uint32_t width = 64, uint32_t height = 32) {
    GX2Surface s{};
    s.dim = Latte::E_DIM::DIM_2D;
    s.width = width;
    s.height = height;
    s.depth = 1;
    s.numLevels = 1;
    s.format = format;
    s.tileMode = mode;
    s.resFlag = usage;
    gx2calc::CalcSurfaceSizeAndAlignment(&s);
    return s;
}

void round_trip(F fmt, unsigned usage, size_t bpp, T mode, uint32_t width = 64, uint32_t height = 32) {
    GX2Surface src = surface(fmt, T::TM_LINEAR_SPECIAL, usage, width, height);
    GX2Surface dst = surface(fmt, mode, usage, width, height);
    const auto f = guest_format(src);
    assert(f.bytesPerBlock == bpp && f.depth == bool(usage & 4));
    std::vector<uint8_t> in(src.imageSize), out(src.imageSize), tiled(dst.imageSize);
    // Independent values for every component, including alpha. No color
    // conversion or clamping is allowed in a guest-to-guest memory copy.
    for (size_t i = 0; i < in.size(); ++i) in[i] = uint8_t(i * 83 + i / 17 + 13);
    assert(copy_texels(&src, in.data(), 0, 0, &dst, tiled.data(), 0, 0, width, height));
    assert(copy_texels(&dst, tiled.data(), 0, 0, &src, out.data(), 0, 0, width, height));
    assert(in == out);
    assert(!copy_texels(&src, in.data(), 0, 1, &dst, tiled.data(), 0, 0, width, height));
}

void invalidation() {
    using namespace gfxdk;
    constexpr unsigned size = 2048 * 512 * 4;
    std::vector<uint8_t> data(size);
    for (unsigned i = 0; i < size; ++i) data[i] = uint8_t(i * 83 + i / 17 + 13);
    auto hash = [&] {
        return (1469598103934665603ull ^ guest_texture::fnv(data.data(), data.size())) * 1099511628211ull;
    };
    SurfaceSet cache;
    constexpr uint32_t addr = 0x10000000;
    auto& s = *cache.byAddr.emplace(addr, std::make_unique<Surface>())->second;
    s.addr = addr;
    s.addrWrites = &cache.addrWrites[addr];
    *s.addrWrites = 7;
    s.writeSeq = 10;
    s.dataSize = size;
    s.img.valid = true;
    s.contentHash = hash();
    s.lastCheckedFrame = 20;
    for (int i = 0; i < 10; ++i) {
        s.dirty = true;
        assert(guest_texture::reuse_invalidated(s, cache, hash()));
        assert(!s.dirty && s.writeSeq == 10 && *s.addrWrites == 7);
    }

    s.dirty = true;
    // Include bytes well outside the 64 sparse samples and all four hash lanes.
    for (unsigned pos : {0u, 3u, 9u, 16u, 24u, 12345u, size / 2 + 739u, size - 1}) {
        data[pos] ^= 1;
        assert(!guest_texture::reuse_invalidated(s, cache, hash()));
        assert(s.dirty);
        data[pos] ^= 1;
    }
    assert(hash() == s.contentHash);
    auto reject = [&](auto& value, auto changed) {
        auto saved = value;
        value = changed;
        assert(!guest_texture::reuse_invalidated(s, cache, s.contentHash));
        assert(s.dirty);
        value = saved;
    };
    reject(s.dataSize, 0);
    reject(s.writeSeq, 0);
    reject(s.img.valid, false);
    reject(s.evicted, true);
    reject(s.gpuWritten, true);
    reject(s.syncWrite, 4);
    reject(s.renderTarget, true);
    reject(s.writebackPending, true);
    reject(s.isDepth, true);
    reject(s.scale, 0.75f);
    reject(s.twin.valid, true);
    reject(s.addrWrites, nullptr);
    auto alias = cache.byAddr.emplace(addr, std::make_unique<Surface>());
    assert(!guest_texture::reuse_invalidated(s, cache, s.contentHash));
    cache.byAddr.erase(alias);
    assert(guest_texture::reuse_invalidated(s, cache, s.contentHash));
    // CPU copies, save-state restores and evictions must force full transfers.
    guest_texture::discard(s);
    assert(s.dirty && !s.dataSize && !s.contentHash && !s.sparseHash && s.lastCheckedFrame == ~0ull);
    assert(!guest_texture::reuse_invalidated(s, cache, 0));
}
}  // namespace

void log_msg(const char*, ...) { ++logged; }

int main() {
    static_assert(uint32_t(F::R32_G32_B32_A32_FLOAT) == 0x823);
    const auto rgba = guest_format(surface(F::R32_G32_B32_A32_FLOAT, T::TM_LINEAR_SPECIAL));
    assert(rgba.image == DkImageFormat_RGBA32_Float && !rgba.depth && !rgba.srgb);
    assert(guest_format(surface(F::R8_G8_B8_A8_SRGB, T::TM_LINEAR_SPECIAL)).srgb);
    // Both light-map inputs from the European game's startup.
    for (uint32_t size : {48u, 32u})
        round_trip(F::R32_G32_B32_A32_FLOAT, 1, 16, T::TM_2D_TILED_THIN1, size, size);
    for (auto mode : {T::TM_1D_TILED_THIN1, T::TM_2D_TILED_THIN1}) {
        round_trip(F::R32_G32_B32_A32_FLOAT, 1, 16, mode);
        round_trip(F::R16_G16_B16_A16_FLOAT, 3, 8, mode);
        round_trip(F::R32_FLOAT, 1, 4, mode);
        round_trip(F::D32_FLOAT, 5, 4, mode);
        round_trip(F::D16_UNORM, 5, 2, mode);
        round_trip(F::R8_G8_B8_A8_UNORM, 3, 4, mode);
        round_trip(F::R8_G8_B8_A8_SRGB, 1, 4, mode);
    }
    invalidation();
    assert(!logged);
    puts("GX2 CPU copies and guest texture reuse passed");
}
