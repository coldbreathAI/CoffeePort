// SPDX-License-Identifier: MPL-2.0
// GX2R uses byte offsets for shader blocks and byte sizes for display lists.
extern "C" void imp_gx2_GX2BeginDisplayListEx(Cpu*);
extern "C" void imp_gx2_GX2EndDisplayList(Cpu*);
extern "C" void imp_gx2_GX2CallDisplayList(Cpu*);
extern "C" void imp_gx2_GX2DirectCallDisplayList(Cpu*);
namespace gx2::buffers {
inline bool attach(uint32_t p, uint32_t base, uint32_t capacity) {
    const uint32_t length = bytes(p);
    if (!length || capacity < length || !resources::valid(base, capacity)) return false;
    std::lock_guard guard(mutex);
    if (allocations.count(ld32(p + 12)) || allocations.count(base)) return false;
    st32(p, ld32(p) & ~(kAllocated | kLocked | kReadOnly));
    st32(p + 12, base);
    return true;
}
inline void bind_uniform(Cpu* c, uint32_t start) {
    const auto p = arg(c, 0), length = bytes(p), ptr = address(p, length);
    const auto slot = arg(c, 1), offset = arg(c, 2);
    if (!ptr || slot >= 16 || offset >= length) return;
    uniform_block(start, slot, ptr + offset, length - offset);
}
inline void display_list(Cpu* c, void (*fn)(Cpu*), bool begin = false) {
    const auto p = arg(c, 0), length = bytes(p), ptr = address(p, length);
    const auto count = begin ? length : arg(c, 1);
    if (!ptr || (ptr & 3) || !count || (count & 3) || count > length) return;
    c->r[3] = ptr;
    c->r[4] = count;
    fn(c);
}
} // namespace gx2::buffers

HLE(gx2, GX2RCreateBufferUserMemory) {
    ret(c, gx2::buffers::attach(arg(c, 0), arg(c, 1), arg(c, 2)));
}
HLE(gx2, GX2RIsUserMemory) { ret(c, !(arg(c, 0) & gx2::buffers::kAllocated)); }
HLE(gx2, GX2RInvalidateMemory) { gx2::buffers::invalidate_range(arg(c, 0), arg(c, 1), arg(c, 2)); }
HLE(gx2, GX2RSetGeometryUniformBlock) { gx2::buffers::bind_uniform(c, mmSQ_GS_UNIFORM_BLOCK_START); }
HLE(gx2, GX2RSetPixelUniformBlock) { gx2::buffers::bind_uniform(c, mmSQ_PS_UNIFORM_BLOCK_START); }
HLE(gx2, GX2RSetVertexUniformBlock) { gx2::buffers::bind_uniform(c, mmSQ_VTX_UNIFORM_BLOCK_START); }
HLE(gx2, GX2RBeginDisplayListEx) { gx2::buffers::display_list(c, imp_gx2_GX2BeginDisplayListEx, true); }
HLE(gx2, GX2RCallDisplayList) { gx2::buffers::display_list(c, imp_gx2_GX2CallDisplayList); }
HLE(gx2, GX2RDirectCallDisplayList) { gx2::buffers::display_list(c, imp_gx2_GX2DirectCallDisplayList); }
HLE(gx2, GX2REndDisplayList) {
    using namespace gx2::buffers;
    const auto p = arg(c, 0), length = bytes(p), ptr = address(p, length);
    if (!ptr || (ptr & 3)) { ret(c, 0); return; }
    c->r[3] = ptr;
    imp_gx2_GX2EndDisplayList(c);
    if (c->r[3] > length) ret(c, 0);
}
HLE(gx2, GX2GetSurfaceSwizzle) {
    auto* surface = gx2::resources::descriptor(arg(c, 0));
    ret(c, surface ? (uint32_t(surface->swizzle) >> 8) & 255 : 0);
}
HLE(gx2, GX2InitSamplerRoundingMode) {
    const auto p = arg(c, 0);
    if (!gx2::resources::valid(p, 12)) return;
    st32(p + 8, (ld32(p + 8) & ~(1u << 28)) | ((arg(c, 1) & 1u) << 28));
}
HLE(gx2, GX2InitSamplerLODAdjust) {
    const auto p = arg(c, 0);
    const float bias = fa(c, 0);
    if (!gx2::resources::valid(p, 12) || !std::isfinite(bias)) return;
    const uint32_t fixed = uint32_t(std::clamp(bias * 32.f, 0.f, 63.f));
    st32(p + 8, (ld32(p + 8) & ~(63u << 20)) | (fixed << 20));
    st32(p, (ld32(p) & 0x7fffffffu) | (uint32_t(bool(arg(c, 1))) << 31));
}
