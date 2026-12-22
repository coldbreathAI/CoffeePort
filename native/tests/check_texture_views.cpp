// Run real GX2 register writes and Deko image selection with in-memory sinks.
#include "gx2/gx2.h"
#include "gx2/target_views.h"
#include "gx2_surface_calc.h"
#include "gx2_texture_regs.h"
#include "gfx/texture_views.h"
#include "gfx/render_mips.h"
#include "Cafe/HW/Latte/ISA/RegDefines.h"
#include "Cafe/HW/Latte/Core/LatteConst.h"
#include <cassert>
#include <unordered_map>

using namespace Latte;
constexpr auto kDim2DArray = uint32_t(E_DIM::DIM_2D_ARRAY), kDim2D = uint32_t(E_DIM::DIM_2D);
void cemu_shim_log(const std::string&) {}
uint32_t regs[0x10000]{};
void set_reg(uint32_t reg, uint32_t value) { assert(reg < 0x10000); regs[reg] = value; }
void set_regs(uint32_t reg, const uint32_t* src, uint32_t n) {
    for (uint32_t i = 0; i < n; ++i) set_reg(reg+i, src[i]);
}
struct {
    uint64_t surfaceEpoch = 1;
    struct { uint64_t feedbackCopies{}; } perf;
} R;
GX2::GX2ColorBuffer color;
GX2::GX2DepthBuffer depth;
GX2::GX2Texture tex;
constexpr uint32_t texturePtr = 0x10000, samplerPtr = 0x11000;
namespace gx2::resources {
bool valid(uint32_t ptr, uint32_t n) {
    return (ptr == texturePtr && n == sizeof(tex)) || (ptr == samplerPtr && n == sizeof(GX2::GX2Sampler));
}
}
uint32_t ld32(uint32_t a) {
    assert(a >= samplerPtr && a < samplerPtr + 12);
    return 0x77000000 + (a - samplerPtr);
}
namespace mem {
void* ptr(uint32_t a) {
    if (a == 1) return &color;
    if (a == 2) return &depth;
    assert(a == 3 || a == texturePtr);
    return &tex;
}
}
template<class T> T* gp(uint32_t a) { return static_cast<T*>(mem::ptr(a)); }
#define HLE(module, name) void name(uint32_t c)
uint32_t argUnit = 0;
uint32_t arg(uint32_t c, unsigned i) { return i == 0 ? c : argUnit; }

enum DkImageType { DkImageType_None, DkImageType_1D, DkImageType_1DArray, DkImageType_2D,
    DkImageType_2DArray, DkImageType_3D, DkImageType_Cubemap, DkImageType_CubemapArray };
enum DkImageSwizzle { DkImageSwizzle_Red, DkImageSwizzle_Green, DkImageSwizzle_Blue,
    DkImageSwizzle_Alpha, DkImageSwizzle_Zero, DkImageSwizzle_One };
enum DkImageFormat { DkImageFormat_RGBA8_Unorm, DkImageFormat_RGBA8_Unorm_sRGB };
struct DkImageView {
    DkImageType type{};
    DkImageFormat format{};
    DkImageSwizzle swizzle[4]{};
    uint16_t layerOffset{}, layerCount{};
    uint8_t mipLevelOffset{}, mipLevelCount{};
};
void dkImageViewDefaults(DkImageView* v, int*) { *v = {}; }
uint32_t null_image_id() { return 0; }
DkImageView descriptors[32];
uint32_t nextSlot = 2;
uint32_t image_descriptor_alloc() { assert(nextSlot < 32); return nextSlot++; }
void image_descriptor_write(uint32_t id, const DkImageView& v) { descriptors[id] = v; }
struct SurfaceDesc {
    uint32_t addr = 0, mipAddr = 0, width = 0, height = 0, slices = 1, pitch = 0, mips = 1, format = 0,
             dim = 1, tileMode = 0, swizzle = 0;
    bool isDepth = false;
};
struct Surface : SurfaceDesc {
    float scale = 1;
    bool gpuWritten = true;
    uint64_t writeSeq = 1;
    struct { bool depth = false; DkImageFormat image{}; } fmt;
    struct {
        bool valid = true;
        int image{};
        uint32_t layers = 1, imageId = 1;
        DkImageType type = DkImageType_2D;
        uint32_t pw{}, ph{};
        std::unordered_map<uint64_t, uint32_t> views;
    } img;
};
Surface* find_or_create_surface(const SurfaceDesc& d, bool render) {
    assert(render);
    if (!d.addr) return nullptr;
    static Surface target;
    static_cast<SurfaceDesc&>(target) = d;
    return &target;
}
constexpr bool g_traceFrame = false;
struct LatteFetchShader;
struct DkVtxAttribState {};
constexpr int kVtxAttribs = 32, kVtxBuffers = 16;
#define trace_event(...) ((void)0)
void destroy_surface_image(Surface*) {}
void create_surface_image_or_reset(std::unique_ptr<Surface>& s) {
    s->img.pw = s->width;
    s->img.ph = s->height;
    s->img.layers = s->slices;
}
void note_write(Surface* s) { ++s->writeSeq; }
unsigned transfers{}, copied{}, blitted{};
void transfer_begin() { assert(!transfers); ++transfers; }
void transfer_end() { assert(transfers == 1); --transfers; }
void copy_image(Surface*, unsigned src, unsigned, Surface*, unsigned dst, unsigned,
                unsigned width, unsigned height, unsigned layers) {
    assert(src == dst && layers == 2 && width == (32u >> src) && height == (16u >> src));
    assert(transfers && src == copied % 3);
    ++copied;
}
void blit(Surface*, unsigned src, unsigned a, unsigned w, unsigned h, Surface*, unsigned dst,
          unsigned b, unsigned dw, unsigned dh) {
    assert(src == dst && w == dw && h == dh && w == (32u >> src) && h == (16u >> src));
    assert(a == b && a == blitted % 2 && src == blitted / 2);
    ++blitted;
}
#include "texture_views.inc"

void init(GX2Surface& s, uint32_t tag, uint32_t size = 512) {
    s = {};
    s.dim = E_DIM::DIM_2D;
    s.width = size;
    s.height = size;
    s.depth = 1;
    s.numLevels = 6;
    s.format = E_GX2SURFFMT::R8_G8_B8_A8_UNORM;
    s.tileMode = E_GX2TILEMODE::TM_2D_TILED_THIN1;
    s.swizzle = tag;
    s.imagePtr = 0x100000;
    s.mipPtr = 0x800000;
    gx2calc::CalcSurfaceSizeAndAlignment(&s);
}

const uint32_t* bind(uint32_t first, uint32_t levels, uint32_t layer, uint32_t count) {
    tex.viewFirstMip = first;
    tex.viewNumMips = levels;
    tex.viewFirstSlice = layer;
    tex.viewNumSlices = count;
    tex.compSel = 0x00010203;
    GX2::GX2InitTextureRegs(&tex);
    set_texture(3, 0x100, 0);
    return regs + 0x100;
}

void color_and_texture(uint32_t swizzle, uint32_t size) {
    init(color.surface, swizzle, size);
    if (size == 32) color.surface.mipPtr = 0x800500;
    tex.surface = color.surface;
    const auto d = texture_desc(bind(0, color.surface.numLevels, 0, 1), false);
    uint32_t slice{}, count{};
    color.viewNumSlices = 1;
    std::unordered_multimap<uint32_t, std::unique_ptr<Surface>> rendered;
    for (uint32_t mip = 0; mip < color.surface.numLevels; ++mip) {
        color.viewMip = mip;
        GX2::GX2InitColorBufferRegs(&color);
        GX2SetColorBuffer(1);
        const SurfaceDesc draw = *color_target(regs, 0, &slice, nullptr);
        auto* clear = surface_from_color_buffer(1, &slice, &count);
        assert(clear && clear->addr == draw.addr && clear->swizzle == draw.swizzle);
        assert(draw.width == clear->width && clear->pitch == draw.pitch);
        if (!mip) {
            assert(draw.addr == d.addr && draw.swizzle == d.swizzle);
            assert(draw.addr == color.surface.imagePtr && draw.swizzle == swizzle);
        } else {
            auto* s = rendered.emplace(draw.addr, std::make_unique<Surface>())->second.get();
            static_cast<SurfaceDesc&>(*s) = draw;
            assert(gfx::render_mips::game_level(d, mip, rendered) == s);
        }
    }
}

void depth_and_layers() {
    init(depth.surface, 0);
    depth.surface.format = E_GX2SURFFMT::D32_FLOAT;
    depth.surface.dim = E_DIM::DIM_2D_ARRAY;
    depth.surface.depth = 4;
    gx2calc::CalcSurfaceSizeAndAlignment(&depth.surface);
    depth.viewFirstSlice = 2;
    depth.viewNumSlices = 1;
    uint32_t slice{}, count{};
    for (uint32_t mip : {0, 1, 2}) {
        depth.viewMip = mip;
        GX2::GX2InitDepthBufferRegs(&depth);
        GX2SetDepthBuffer(2);
        const SurfaceDesc draw = *depth_target(regs, &slice);
        assert(draw.isDepth && slice == 2 && draw.width == (512u >> mip) && draw.slices == 4);
        const auto* clear = surface_from_depth_buffer(2, &slice, &count);
        assert(clear && clear->addr == draw.addr && clear->width == draw.width && count == 1 && slice == 2);
        if (mip == 1) assert(clear->addr == depth.surface.mipPtr);
        if (mip == 2) assert(clear->addr == depth.surface.mipPtr + depth.surface.mipOffset[1]);
    }
    for (auto dim : {E_DIM::DIM_2D_ARRAY_MSAA, E_DIM::DIM_1D_ARRAY, E_DIM::DIM_CUBEMAP, E_DIM::DIM_3D}) {
        depth.surface.dim = dim;
        depth.surface.depth = 6;
        assert(gx2::target_views::layers(depth.surface, 1) == (dim == E_DIM::DIM_3D ? 3 : 6));
    }
    for (uint32_t invalid : {6u, 32u, UINT32_MAX}) {
        depth.viewMip = invalid;
        GX2SetDepthBuffer(2);
        assert(!depth_target(regs, &slice) && !surface_from_depth_buffer(2, &slice, &count));
    }
    depth.surface.mipPtr = UINT32_MAX - 100;
    assert(!gx2::target_views::storage(depth.surface, 2));
    depth.surface.mipPtr = 0;
    assert(!gx2::target_views::storage(depth.surface, 2));
}

void sample_views() {
    init(tex.surface, 0x400);
    tex.surface.dim = E_DIM::DIM_2D_ARRAY;
    tex.surface.depth = 4;
    Surface s;
    auto* all = bind(0, 6, 0, 4);
    static_cast<SurfaceDesc&>(s) = texture_desc(all, false);
    s.img.layers = 4;
    assert(s.mips == 6 && s.slices == 4 && sampled_view_id(&s, all) == 1);
    auto view = [&](unsigned first, unsigned levels, unsigned layer, unsigned count) {
        return sampled_view_id(&s, bind(first, levels, layer, count));
    };
    const auto a = view(1, 2, 1, 3);
    const auto& v = descriptors[a];
    assert(a > 1 && v.mipLevelOffset == 1 && v.mipLevelCount == 2 && v.layerOffset == 1 && v.layerCount == 3);
    assert(view(1, 1, 1, 3) != a && view(2, 1, 1, 3) != a);
    assert(view(1, 2, 1, 2) != a && view(1, 2, 2, 2) != a);
    assert(view(1, 2, 1, 3) == a);
    s.fmt.depth = true;
    assert(view(2, 2, 0, 4) != 1);
    tex.surface.dim = E_DIM::DIM_2D_ARRAY_MSAA;
    tex.surface.aa = 2;
    auto* ms = bind(0, 1, 2, 1);
    assert(texture_desc(ms, false).mips == 1);
    const auto range = gfx::texture_views::select(ms, 1, 4);
    assert(range.first == 0 && !range.last && range.baseLayer == 2 && range.lastLayer == 2);
    tex.surface.aa = 0;
    tex.surface.dim = E_DIM::DIM_CUBEMAP;
    tex.surface.depth = 12;
    s.fmt.depth = false;
    s.img.layers = s.slices = 12;
    s.img.views.clear();
    const auto cube = view(0, 1, 6, 6);
    assert(cube > 1 && descriptors[cube].type == DkImageType_CubemapArray);
    assert(descriptors[cube].layerOffset == 6 && descriptors[cube].layerCount == 6);
    tex.surface.depth = 6;
    s.img.layers = s.slices = 6;
    s.img.views.clear();
    assert(descriptors[view(0, 1, 0, 6)].type == DkImageType_CubemapArray);
    s.dim = uint32_t(E_DIM::DIM_CUBEMAP);
    s.img.views.clear();
    assert(descriptors[view(0, 6, 0, 6)].type == DkImageType_CubemapArray);
}

void compute_bindings() {
    init(tex.surface, 0x300);
    const uint32_t* expected = bind(0, 3, 0, 1);
    const uint32_t unit = LATTE_NUM_MAX_TEX_UNITS - 1;
    const uint32_t vs = REGADDR::SQ_TEX_RESOURCE_WORD0_N_VS + unit * 7;
    const uint32_t sampler = REGADDR::SQ_TEX_SAMPLER_WORD0_0 + (SAMPLER_BASE_INDEX_VERTEX + unit) * 3;
    argUnit = unit;
    GX2SetComputeTexture(texturePtr);
    GX2SetComputeSampler(samplerPtr);
    assert(!std::memcmp(regs + vs, expected, 7 * sizeof(uint32_t)));
    for (unsigned i = 0; i < 3; ++i) assert(regs[sampler + i] == ld32(samplerPtr + i * 4));
    assert(!regs[REGADDR::SQ_TEX_RESOURCE_WORD0_N_PS + unit * 7]);
    assert(!regs[REGADDR::SQ_TEX_SAMPLER_WORD0_0 + unit * 3]);
    argUnit = LATTE_NUM_MAX_TEX_UNITS;
    GX2SetComputeTexture(texturePtr);
    GX2SetComputeSampler(samplerPtr);
    assert(!regs[vs + 7] && !regs[sampler + 3]);
    argUnit = 0;
    GX2SetComputeTexture(0);
    GX2SetComputeSampler(UINT32_MAX);
    assert(!regs[REGADDR::SQ_TEX_RESOURCE_WORD0_N_VS]);
}

void feedback() {
    Surface s;
    s.writeSeq = 0;
    s.width = s.img.pw = 32;
    s.height = s.img.ph = 16;
    s.img.layers = s.slices = 2;
    s.mips = 3;
    auto* a = feedback_copy(&s);
    assert(a != &s && a->mips == 3 && copied == 3 && !transfers);
    const uint64_t seq = a->writeSeq;
    assert(feedback_copy(&s) == a && copied == 3 && a->writeSeq == seq);
    note_write(&s);
    assert(feedback_copy(&s) == a && copied == 6 && a->writeSeq > seq);
    Surface z = s;
    z.fmt.depth = z.isDepth = true;
    assert(feedback_copy(&z) != &z && blitted == 6 && R.perf.feedbackCopies == 3);
}

int main() {
    for (uint32_t mode : {0, 1, 2, 3, 16}) {
        SurfaceDesc desc;
        desc.tileMode = mode;
        gx2::target_views::decode_color(desc, 0x200700);
        assert(!desc.swizzle && desc.addr == 0x200700);
    }
    VertexLayout layout{};
    assert(layout.bind(7, 12, 0) == 0);
    assert(layout.bind(7, 20, 2) == 1 && layout.bind(7, 16, 0) == 0);
    assert(layout.bind(7, 24, 1) == 2 && layout.groups[1].divisor == 2);
    assert(layout.groups[0].attributeEnd == 16 && layout.groups[1].attributeEnd == 20);
    for (int i = 3; i < kVtxBuffers; ++i)
        assert(layout.bind(i, 8, 3) == i);
    assert(layout.bind(0, 8, 3) == -1 && layout.bind(7, 12, 0) == 0);
    for (unsigned i = 0; i < 8; ++i) {
        color_and_texture(i << 8, 512);
        color_and_texture(i << 8, 32);
    }
    depth_and_layers();
    sample_views();
    compute_bindings();
    feedback();
}
