// CPU-backed texture uploads. A GX2 cache invalidation asks us to re-read the
// guest bytes. A new image, CPU copy or state restore needs a fresh transfer.
#pragma once

#include <cstring>

#include "dk_surfaces.h"

namespace gfxdk::guest_texture {
// Four independent lanes: one multiply chain is latency-bound.
inline uint64_t fnv(const uint8_t* p, size_t n) {
    uint64_t h[4] = {0x9E3779B97F4A7C15ull, 0xC2B2AE3D27D4EB4Full, 0x165667B19E3779F9ull, 0x27D4EB2F165667C5ull};
    size_t i = 0;
    for (; n - i >= 32; i += 32)
        for (int l = 0; l < 4; l++) {
            uint64_t word;
            memcpy(&word, p + i + l * 8, sizeof(word));
            h[l] = (h[l] ^ word) * 0xFF51AFD7ED558CCDull;
            h[l] ^= h[l] >> 32;
        }
    uint64_t r = h[0] ^ (h[1] * 31) ^ (h[2] * 1009) ^ (h[3] * 65537);
    for (; i < n; ++i) r = (r ^ p[i]) * 0x100000001B3ull;
    return r ^ (r >> 29) ^ uint64_t(n);
}

inline void discard(Surface& s) {
    s.dirty = true;
    s.lastCheckedFrame = ~0ull;
    s.dataSize = 0;
    s.contentHash = s.sparseHash = 0;
}

// Called only after hashing every byte of every uploaded level, even when
// sparse samples match. Aliases still need note_write() to establish ordering.
inline bool reuse_invalidated(Surface& s, const SurfaceSet& surfaces, uint64_t fullHash) {
    if (!s.dirty || !s.dataSize || !s.writeSeq || s.contentHash != fullHash || !s.img.valid || s.evicted ||
        s.gpuWritten || s.renderTarget || s.syncWrite || s.writebackPending || s.isDepth || s.scale != 1.0f ||
        s.twin.valid || !s.addrWrites || surfaces.byAddr.count(s.addr ? s.addr : s.mipAddr) != 1)
        return false;
    s.dirty = false;
    return true;
}
}  // namespace gfxdk::guest_texture
