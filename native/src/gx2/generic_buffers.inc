// GX2RBuffer is four guest-endian words. Keep allocation ownership and the
// matching release callback outside guest descriptors, which can be copied.
#include <atomic>
#include <string>

namespace gx2::buffers {
constexpr uint32_t kAllocated = 1u << 29, kLocked = 1u << 30, kReadOnly = 1u << 22;
constexpr uint32_t kNoFree = 1u << 23, kNoGpuInvalidate = 1u << 21;
struct Allocation { uint32_t bytes, free_fn; std::string name; };
static std::unordered_map<uint32_t, Allocation> allocations;
static std::atomic_uint debug_flags{0};

inline bool descriptor(uint32_t p) {
    return !(p & 3) && resources::valid(p, 16);
}
inline uint32_t bytes(uint32_t p) {
    if (!descriptor(p)) return 0;
    uint64_t n = uint64_t(ld32(p + 4)) * ld32(p + 8);
    return n && n <= mem::kMem2End - mem::kMem2Start ? uint32_t(n) : 0;
}
inline uint32_t address(uint32_t p, uint32_t n) {
    if (!n) return 0;
    uint32_t ptr = ld32(p + 12);
    if (!resources::valid(ptr, n)) return 0;
    return ptr;
}
inline uint32_t index_size(uint32_t type) {
    return type == 0 || type == 4 ? 2 : type == 1 || type == 9 ? 4 : 0;
}
inline void free_memory(Cpu* c, uint32_t fn, uint32_t flags, uint32_t addr) {
    if (fn) guest_call(c, fn, {flags, addr});
    else mem_default_free(addr);
}

inline bool create(Cpu* c, uint32_t p) {
    const uint32_t size = bytes(p);
    if (!size) return false;
    const Allocator cb = selected_allocator();
    {
        std::lock_guard<std::mutex> guard(mutex);
        if (allocations.count(ld32(p + 12))) return false;
    }
    const uint32_t flags = (ld32(p) & ~(kLocked | kReadOnly)) | kAllocated;
    const uint32_t aligned = (size + 63) & ~63u;
    const uint32_t ptr = cb.alloc ? guest_call(c, cb.alloc, {flags, aligned, 256})
                                  : mem_default_alloc(aligned, 256);
    if (!ptr) return false;
    if (!resources::valid(ptr, aligned)) {
        LOG("[gx2r] allocation outside guest memory");
        return false;
    }
    // Never call a guest callback with the allocation table locked.
    std::lock_guard<std::mutex> guard(mutex);
    if (!allocations.emplace(ptr, Allocation{aligned, cb.release, {}}).second) {
        LOG("[gx2r] duplicate live allocation %08X", ptr);
        return false;
    }
    st32(p, flags);
    st32(p + 12, ptr);
    return true;
}
inline void destroy(Cpu* c, uint32_t p, uint32_t options) {
    if (!descriptor(p)) return;
    const uint32_t addr = ld32(p + 12), flags = ld32(p);
    if (!addr || !(flags & kAllocated)) return;
    uint32_t release;
    {
        std::lock_guard<std::mutex> guard(mutex);
        auto it = allocations.find(addr);
        if (it == allocations.end()) return;
        release = it->second.free_fn;
        allocations.erase(it);
        st32(p, flags & ~(kLocked | kReadOnly | kAllocated));
        if (options & kNoFree) return;
        st32(p + 12, 0);
    }
    wait_for_buffer_users();
    free_memory(c, release, flags, addr);
}
inline void invalidate_range(uint32_t f, uint32_t ptr, uint32_t n) {
    if (!resources::valid(ptr, n) || (f & kNoGpuInvalidate)) return;
    // Invalidate only the resource classes this descriptor can represent.
    const uint32_t mask = ((f & 1) ? 2u : 0u) | ((f & 0x30) ? 1u : 0u) |
                          ((f & 0x40) ? 4u : 0u) | ((f & 0x80) ? 8u : 0u);
    emit(OP_INVALIDATE, {mask ? mask : 1u, ptr, n});
}
inline void invalidate(uint32_t p, uint32_t options) {
    uint32_t n = bytes(p), ptr = address(p, n);
    if (ptr) invalidate_range(ld32(p) | options, ptr, n);
}
inline void set_name(uint32_t p, uint32_t name) {
    if (!descriptor(p)) return;
    std::string label;
    for (uint32_t i = 0; name && i < 96 && resources::valid(name, i + 1); ++i) {
        unsigned char ch = *mem::ptr(name + i);
        if (!ch) break;
        label.push_back(ch >= 32 && ch < 127 ? char(ch) : '?');
    }
    std::lock_guard<std::mutex> guard(mutex);
    if (auto i = allocations.find(ld32(p + 12)); i != allocations.end())
        i->second.name = std::move(label);
}
} // namespace gx2::buffers

// Cemu GX2_Memory.cpp: the general allocator is the fallback until a
// GX2R-specific pair is installed. Live buffers keep their original release.
static void set_gx2_allocator(Cpu* c, gx2::buffers::Allocator& target) {
    using namespace gx2::buffers;
    const uint32_t alloc = arg(c, 0), release = arg(c, 1);
    if (bool(alloc) != bool(release) ||
        (alloc && (!dispatch::lookup(alloc) || !dispatch::lookup(release)))) {
        LOG("[gx2r] invalid allocator pair");
        return;
    }
    std::lock_guard<std::mutex> guard(mutex);
    target = {alloc, release};
}
HLE(gx2, GX2RSetAllocator) { set_gx2_allocator(c, gx2::buffers::allocator); }
HLE(gx2, GX2SetDefaultAllocator) { set_gx2_allocator(c, gx2::buffers::default_allocator); }
HLE(gx2, GX2RCreateBuffer) { ret(c, gx2::buffers::create(c, arg(c, 0))); }
#include "generic_resource_api.inc"
HLE(gx2, GX2RDestroyBufferEx) { gx2::buffers::destroy(c, arg(c, 0), arg(c, 1)); }
HLE(gx2, GX2RBufferExists) {
    using namespace gx2::buffers;
    const auto p = arg(c, 0);
    ret(c, address(p, bytes(p)) != 0);
}
HLE(gx2, GX2RGetBufferAlignment) { ret(c, 256); }
HLE(gx2, GX2RGetBufferAllocationSize) { ret(c, (gx2::buffers::bytes(arg(c, 0)) + 63) & ~63u); }
HLE(gx2, GX2RLockBufferEx) {
    using namespace gx2::buffers;
    uint32_t p = arg(c, 0), addr = address(p, bytes(p));
    if (addr) {
        const auto flags = ld32(p);
        if (flags & ((1u << 14) | (1u << 16))) gx2::wait_for_buffer_users();
        st32(p, flags | kLocked | (arg(c, 1) & kReadOnly));
    }
    ret(c, addr);
}
HLE(gx2, GX2RInvalidateBuffer) { gx2::buffers::invalidate(arg(c, 0), arg(c, 1)); }
HLE(gx2, GX2RUnlockBufferEx) {
    using namespace gx2::buffers;
    uint32_t p = arg(c, 0);
    if (!descriptor(p)) return;
    const auto f = ld32(p);
    if (!(f & kReadOnly)) invalidate(p, arg(c, 1));
    st32(p, f & ~(kLocked | kReadOnly));
}
HLE(gx2, GX2RSetAttributeBuffer) {
    using namespace gx2::buffers;
    const uint32_t p = arg(c, 0), n = bytes(p), base = address(p, n);
    const uint32_t slot = arg(c, 1), stride = arg(c, 2), offset = arg(c, 3);
    if (!base || offset >= n || slot >= 16) return;
    uint32_t w[7] = {base + offset, n - offset - 1, (stride & 0xFFFF) << 11, 0, 0, 0, 0xC0000000};
    set_regs(mmSQ_VTX_ATTRIBUTE_BLOCK_START + slot * 7, w, 7);
}
HLE(gx2, GX2RDrawIndexed) {
    using namespace gx2::buffers;
    const uint32_t p = arg(c, 1), n = bytes(p), base = address(p, n);
    const uint32_t type = arg(c, 2), count = arg(c, 3), step = index_size(type);
    if (!base || !count || !step) return;
    const uint64_t offset = uint64_t(arg(c, 4)) * ld32(p + 4);
    if (offset >= n || uint64_t(count) * step > n - offset) return;
    gx2::emit(gx2::OP_DRAW_INDEXED, {arg(c, 0), count, type, base + uint32_t(offset), arg(c, 5), arg(c, 6)});
}
HLE(gx2, GX2RSetBufferName) { gx2::buffers::set_name(arg(c, 0), arg(c, 1)); }
HLE(gx2, GX2RGetDebugOptions) { ret(c, gx2::buffers::debug_flags.load(std::memory_order_relaxed)); }
HLE(gx2, GX2RSetDebugOptions) { gx2::buffers::debug_flags.store(arg(c, 0), std::memory_order_relaxed); }
HLE(gx2, GX2TempGetResourceCount) {
    std::scoped_lock lk(gx2::buffers::mutex, gx2::resources::resource_mutex);
    ret(c, uint32_t(gx2::buffers::allocations.size() + gx2::resources::owned.size()));
}
HLE(gx2, GX2TempDumpResources) {
    std::lock_guard<std::mutex> guard(gx2::buffers::mutex);
    size_t i = 0;
    for (const auto& [ptr, info] : gx2::buffers::allocations) {
        LOG("[gx2r] buffer %08X %u bytes %s", ptr, info.bytes, info.name.c_str());
        if (++i == 32) break;
    }
}
HLE(gx2, GX2GetSurfaceFormatBits) {
    const auto fmt = static_cast<Latte::E_GX2SURFFMT>(arg(c, 0));
    ret(c, Latte::GetFormatBits(fmt) / (Latte::IsCompressedFormat(fmt) ? 16 : 1));
}
HLE(gx2, GX2InitSamplerFilterAdjust) {
    const uint32_t p = arg(c, 0);
    if (!gx2::resources::valid(p, 12)) return;
    const uint32_t filter = (unsigned(bool(arg(c, 1))) << 14) |
                            ((arg(c, 2) & 7) << 15) | ((arg(c, 3) & 3) << 18);
    st32(p + 8, (ld32(p + 8) & ~0xFC000u) | filter);
}
