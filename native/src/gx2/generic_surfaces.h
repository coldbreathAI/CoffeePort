// Resource management and CPU texture windows for guest GX2 programs.
#pragma once
#ifdef NEXO_GENERIC
#include <algorithm>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include "gx2_surface_calc.h"
#include "gx2_cmd.h"
#include "runtime.h"

uint32_t mem_default_alloc(uint32_t size, int32_t align);
void mem_default_free(uint32_t p);

// Both GX2R buffers and surfaces use the same pair. Copy it under the lock,
// then call guest code only after unlocking. Keep release paired for life.
namespace gx2::buffers {
struct Allocator { uint32_t alloc = 0, release = 0; };
inline std::mutex mutex;
inline Allocator allocator, default_allocator;
inline Allocator selected_allocator() {
    std::lock_guard lock(mutex);
    return allocator.alloc ? allocator : default_allocator;
}
}

namespace gx2::resources {
using namespace Latte;
using Info = LatteAddrLib::AddrSurfaceInfo_OUT;

inline bool valid(uint32_t ptr, uint32_t size) {
    const uint64_t end = uint64_t(ptr) + size;
    return size && ((ptr >= mem::kMem2Start && end <= mem::kMem2End) ||
                    (ptr >= mem::kRuntimeStart && end <= mem::kRuntimeEnd) ||
                    (ptr >= mem::kMem1 && end <= mem::kMem1 + mem::kMem1Size) ||
                    (ptr >= mem::kFgBucket && end <= mem::kFgBucket + mem::kFgBucketSize) ||
                    (ptr >= 0x10000 && end <= 0x4000000));
}
// Internal surfaces can live in a host staging region. An API output or a
// guest-authored callback table must never overlap those private bytes.
inline bool guest_range(uint32_t ptr, uint32_t size) {
    return valid(ptr, size) && (uint64_t(ptr) + size <= mem::kHostStart || ptr >= mem::kRuntimeEnd);
}
inline GX2Surface* descriptor(uint32_t addr) {
    return valid(addr, sizeof(GX2Surface)) && !(addr & 3) ? reinterpret_cast<GX2Surface*>(mem::ptr(addr)) : nullptr;
}
inline bool supported(const GX2Surface& s) {
    const uint32_t tile = uint32_t(s.tileMode.value());
    const uint32_t bits = GetFormatBits(s.format.value());
    return s.width && s.width <= 8192 && s.height && s.height <= 8192 && s.depth && s.depth <= 2048 &&
           s.numLevels <= 14 && uint32_t(s.dim.value()) <= 7 && (tile <= 16 || tile == 32) &&
           bits && bits != 96 && uint32_t(s.aa) <= 3 &&
           uint64_t(s.width) * s.height * s.depth * (bits / 8) * (1u << uint32_t(s.aa)) /
               (IsCompressedFormat(s.format.value()) ? 16 : 1) <= 0x20000000ull;
}

// Latte reports a pitch in elements (blocks for BCn). Each level has its
// own alignment and may use a different tile mode than the base image.
inline uint32_t mip_pitch(uint32_t ptr, uint32_t level) {
    auto* s = descriptor(ptr);
    if (!s || !supported(*s) || level >= s->numLevels) return 0;
    Info info{};
    gx2calc::CalculateSurfaceInfo(s, level, &info);
    return info.pitch;
}

// One layer at this level, including tile padding and all samples. BC
// pitch and height are measured in blocks, never individual pixels.
inline uint32_t mip_slice_size(uint32_t ptr, uint32_t level) {
    auto* s = descriptor(ptr);
    if (!s || !supported(*s) || level >= s->numLevels) return 0;
    Info info{};
    gx2calc::CalculateSurfaceInfo(s, level, &info);
    const uint64_t bytes = uint64_t(info.pitch) * info.height *
        (GetFormatBits(s->format.value()) / 8u) * (1u << uint32_t(s->aa));
    return bytes <= UINT32_MAX ? uint32_t(bytes) : 0;
}
inline uint32_t swizzle_offset(uint32_t ptr, uint32_t level) {
    auto* s = descriptor(ptr);
    if (!s || !supported(*s) || level >= s->numLevels) return 0;
    const auto tile=uint32_t(s->tileMode.value()),swizzle=uint32_t(s->swizzle);
    if (tile < 4 || tile > 15 || level >= ((swizzle>>16)&255u)) return 0;
    return swizzle & 0xffff;
}

struct Range { uint32_t addr = 0, size = 0; };
inline Range region(const GX2Surface& s, int32_t level) {
    // -1 names the complete mip allocation. mipOffset[0] spans the base image.
    if (level < -1 || level >= int32_t(s.numLevels) || s.numLevels > 14) return {};
    uint32_t addr = level == 0 ? s.imagePtr : s.mipPtr;
    uint32_t size = level == 0 ? s.imageSize : s.mipSize;
    if (!valid(addr, size)) return {};
    if (level > 0) {
        const uint32_t start = level == 1 ? 0u : uint32_t(s.mipOffset[level - 1]);
        const uint32_t end = uint32_t(level + 1) == s.numLevels ? size : uint32_t(s.mipOffset[level]);
        if (start >= end || end > size) return {};
        addr += start;
        size = end - start;
    }
    return {addr, size};
}
inline void invalidate(Range data) {
    // The texture cache uses flag 2. Split large invalidations at the backend's cutoff.
    while (data.size) {
        const uint32_t step = std::min(data.size, 0x08000000u);
        emit(OP_INVALIDATE, {2u, data.addr, step});
        data.addr += step;
        data.size -= step;
    }
}

// Guest allocations are contiguous, with an aligned start for the mip chain.
// Never free guest-supplied memory, even if a descriptor was copied or reused.
inline std::mutex resource_mutex;
struct SurfaceAllocation { uint32_t image, flags, release; };
inline std::unordered_map<uint32_t, SurfaceAllocation> owned;
inline bool create(uint32_t ptr, uint32_t flags, bool user, uint32_t image = 0,
                   uint32_t mips = 0, Cpu* cpu = nullptr) {
    auto* out = descriptor(ptr);
    if (!out || !supported(*out)) return false;
    constexpr uint32_t allocated = 1u << 29, locked = 1u << 30;
    flags = (flags & ~(allocated | locked)) | (user ? 0u : allocated);
    const auto cb = !user && cpu ? buffers::selected_allocator() : buffers::Allocator{};
    GX2Surface s = *out;
    if (!user) s.resFlag = flags;
    gx2calc::CalcSurfaceSizeAndAlignment(&s);
    s.resFlag = flags;
    const uint32_t align = std::max<uint32_t>(64, s.alignment);
    if (!s.imageSize || (align & (align - 1)) || align > 0x1000000) return false;
    if (user) {
        // A streamed texture may initially have only the smaller levels.
        // Keep the two guest allocations independent. region() checks the
        // requested allocation before a lock, an invalidation or a CPU view.
        if ((image && !valid(image, s.imageSize)) ||
            (mips && s.mipSize && !valid(mips, s.mipSize))) return false;
    } else {
        const uint64_t offset = (uint64_t(s.imageSize) + align - 1) & ~uint64_t(align - 1);
        const uint64_t total = offset + s.mipSize;
        if (total > mem::kMem2End - mem::kMem2Start) return false;
        // Reserve the descriptor before a potentially reentrant guest call.
        // An empty reservation owns no guest memory and cannot be destroyed.
        {
            std::lock_guard lk(resource_mutex);
            if (!owned.emplace(ptr, SurfaceAllocation{}).second) return false;
        }
        struct Reservation {
            uint32_t ptr;
            ~Reservation() {
                if (!ptr) return;
                std::lock_guard lk(resource_mutex);
                owned.erase(ptr);
            }
        } reservation{ptr};
        image = cb.alloc ? guest_call(cpu, cb.alloc, {flags, uint32_t(total), align})
                         : mem_default_alloc(uint32_t(total), int32_t(align));
        if (!valid(image, uint32_t(total)) || (image & (align - 1)) ||
            (image < ptr + sizeof(GX2Surface) && ptr < uint64_t(image) + total)) return false;
        mips = s.mipSize ? image + uint32_t(offset) : 0;
        s.imagePtr = image;
        s.mipPtr = mips;
        std::lock_guard lk(resource_mutex);
        owned.at(ptr) = {image, flags, cb.release};
        reservation.ptr = 0;
        *out = s;
        return true;
    }
    s.imagePtr = image;
    s.mipPtr = s.mipSize ? mips : 0;
    {
        std::lock_guard<std::mutex> lk(resource_mutex);
        if (owned.count(ptr)) return false;
        *out = s;
    }
    return true;
}
inline void destroy(uint32_t ptr, Cpu* cpu = nullptr, uint32_t options = 0) {
    GX2Surface* s = descriptor(ptr);
    if (!s) return;
    SurfaceAllocation allocation{};
    {
        std::lock_guard<std::mutex> lk(resource_mutex);
        if (auto it = owned.find(ptr); it != owned.end()) {
            allocation = it->second;
            if (!allocation.image || (allocation.release && !cpu)) return;
            owned.erase(it);
        }
        s->imagePtr = 0;
        s->mipPtr = 0;
    }
    if (!allocation.image || (options & (1u << 23))) return;
    if (cpu) gx2::wait_for_buffer_users();
    if (allocation.release)
        guest_call(cpu, allocation.release, {allocation.flags | (options & 0xf80000), allocation.image});
    else mem_default_free(allocation.image);
}

struct Window {
    Range memory;
    uint32_t linear, pitch, columns, rows, slice, bytes, endian;
    bool depth;
    Info info;
    uint32_t swizzle;
};

// The aperture must use the exact stride reported by GX2GetSurfaceMipPitch.
inline bool transfer(const Window& w, bool writeback) {
    const auto& info = w.info;
    const auto tm = info.hwTileMode;
    LatteAddrLib::CachedSurfaceAddrInfo cache{};
    if (TM_IsMacroTiled(tm))
        LatteAddrLib::SetupCachedSurfaceAddrInfo(&cache, w.slice, 0, w.bytes * 8, info.pitch, info.height,
            info.depth, 1, tm, w.depth, (w.swizzle >> 8) & 1, (w.swizzle >> 9) & 3);
    auto* data = mem::ptr(w.memory.addr);
    auto* linear = mem::ptr(w.linear);
    for (uint32_t y = 0; y < w.rows; ++y) {
        auto* row = linear + size_t(y) * w.pitch;
        for (uint32_t x = 0; x < w.columns; ++x) {
            uint32_t off;
            if (tm == E_HWTILEMODE::TM_LINEAR_GENERAL || tm == E_HWTILEMODE::TM_LINEAR_ALIGNED)
                off = LatteAddrLib::ComputeSurfaceAddrFromCoordLinear(x, y, w.slice, 0, w.bytes * 8, info.pitch, info.height, info.depth);
            else if (!TM_IsMacroTiled(tm))
                off = LatteAddrLib::ComputeSurfaceAddrFromCoordMicroTiled(x, y, w.slice, w.bytes * 8, info.pitch, info.height, tm, w.depth);
            else
                off = LatteAddrLib::ComputeSurfaceAddrFromCoordMacroTiledCached(x, y, &cache);
            if (uint64_t(off) + w.bytes > w.memory.size) return false;
            const uint32_t pos = x * w.bytes;
            if (w.endian == 0) {
                if (writeback) memcpy(data + off, row + pos, w.bytes);
                else memcpy(row + pos, data + off, w.bytes);
            } else {
                const uint32_t mask = w.endian == 1 ? 1 : w.endian == 2 ? 3 : 2;
                for (uint32_t k = 0; k < w.bytes; ++k) {
                    const uint32_t i = (pos + k) ^ mask;
                    if (writeback) data[off + k] = row[i];
                    else row[i] = data[off + k];
                }
            }
        }
    }
    return true;
}

inline std::unordered_map<uint32_t, Window> windows;
inline uint32_t next_handle = 1;
inline bool open_window(uint32_t ptr, uint32_t level, uint32_t slice, uint32_t endian,
                        uint32_t handleOut, uint32_t addressOut) {
    if (!valid(handleOut, 4) || !valid(addressOut, 4) || handleOut == addressOut) return false;
    st32(handleOut, 0);
    st32(addressOut, 0);
    auto* s = descriptor(ptr);
    if (!s || !supported(*s) || level >= s->numLevels || s->aa || endian > 3 ||
        !s->pitch || s->pitch > 65536 || s->format.value() == E_GX2SURFFMT::NV12_UNORM) return false;
    const auto memory = region(*s, int32_t(level));
    if (!memory.addr) return false;
    Info info{};
    gx2calc::CalculateSurfaceInfo(s, level, &info);
    const uint32_t block = IsCompressedFormat(s->format.value()) ? 4 : 1;
    const uint32_t bytes = GetFormatBits(s->format.value()) / 8;
    const uint32_t cols = (std::max(1u, uint32_t(s->width) >> level) + block - 1) / block;
    const uint32_t rows = (std::max(1u, uint32_t(s->height) >> level) + block - 1) / block;
    if (!bytes || uint64_t(info.pitch) * bytes > 0x20000000) return false;
    const uint32_t pitch = info.pitch * bytes;
    const uint32_t slices = s->dim.value() == E_DIM::DIM_3D ? std::max(1u, uint32_t(s->depth) >> level) : uint32_t(s->depth);
    if (slice >= info.depth || slice >= slices || cols > info.pitch || rows > info.height ||
        (endian && pitch % (endian == 1 ? 2 : 4)) || uint64_t(rows) * pitch > 0x20000000) return false;
    Window window{memory, mem_default_alloc(pitch * rows, 0x100), pitch, cols, rows, slice, bytes, endian,
        (s->resFlag & 4u) != 0, info, uint32_t(s->swizzle)};
    if (!window.linear) return false;
    // Leave no old heap contents in a padded row.
    if (cols * bytes != pitch) memset(mem::ptr(window.linear), 0, size_t(pitch) * rows);
    if (!transfer(window, false)) {
        mem_default_free(window.linear);
        return false;
    }
    std::lock_guard<std::mutex> lk(resource_mutex);
    while (!next_handle || windows.count(next_handle)) ++next_handle;
    const uint32_t id = next_handle++;
    windows.emplace(id, window);
    st32(handleOut, id);
    st32(addressOut, window.linear);
    return true;
}
inline bool close_window(uint32_t handle) {
    Window w{};
    {
        std::lock_guard<std::mutex> lk(resource_mutex);
        const auto it = windows.find(handle);
        if (it == windows.end()) return false;
        w = it->second;
        windows.erase(it);
    }
    const bool ok = transfer(w, true);
    mem_default_free(w.linear);
    if (ok) invalidate(w.memory);
    return ok;
}
}  // namespace gx2::resources
#endif
