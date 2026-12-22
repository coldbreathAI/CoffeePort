// The deko3d renderer's surfaces (dk_surfaces.h): guest surfaces as DkImages in the image heap. A structural
// port of gfx/gl/surfaces.cpp (lookup, LatteAddrLib detiling, sparse hash change detection, GuestRanges, the
// TV scan copy, internal resolution hooks) with images, views and uploads modelled on gfx/vulkan/surfaces.cpp:
// - images: DkImageLayout + DkImage in memory.cpp's image heap; every image whose format can render has
//   DkImageFlags_UsageRender (a texture may later be rendered to), Usage2DEngine where the format allows it,
//   HwCompression on color render targets (WWHD_DK_RT_COMPRESSION=0 turns it off; depth: WWHD_DK_DEPTH_COMPRESSION=1)
// - 1D surfaces are 2D images one row high (deko3d's transfers reject 1D images); their views say 1D
// - uploads: detiled rows into a 32 MiB ring plus shared spill pages, reused by frame fence, and
//   dkCmdBufCopyBufferToImage per level (all layers at once)
// - transfers (uploads, copies, blits) sit between full barriers and invalidate the texture cache after
//   (conservative, plan section 6.3); clears leave their result visible to sampling the same way
// - views: each sampled (type, swizzle) view gets an image descriptor slot (descriptors.cpp)
// Render thread only.
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <stdexcept>
#include <string>
#include <thread>
#include <tuple>
#include <unordered_map>

#include "Cafe/HW/Latte/ISA/LatteReg.h"
#include "Cafe/HW/Latte/ISA/RegDefines.h"
#include "Cafe/HW/Latte/LatteAddrLib/LatteAddrLib.h"
#include "dk_capture.h"
#include "cpu_surface_copy.h"
#include "guest_upload.h"
#include "gfx/render_mips.h"
#include "gfx/texture_levels.h"
#include "dk_draw.h"
#include "dk_surfaces.h"
#include "dk_sync.h"
#include "gx2/gx2.h"
#include "gfx/switch_renderer.h"
#include "gx2_texture_regs.h"
#include "runtime.h"
#include "surf_internal.h"
#include "../../coffee_image.h"
#ifdef NEXO_GENERIC
#include "gx2/generic_gpu.h"
#include "gx2/target_views.h"
#include "gfx/texture_views.h"
#include "hle/coreinit_generic_range.inc"
namespace cafe_screen { bool scan_source(uint32_t target, uint32_t address); }
#endif

Latte::E_GX2SURFFMT LatteTexture_ReconstructGX2Format(const Latte::LATTE_SQ_TEX_RESOURCE_WORD1_N&,
                                                     const Latte::LATTE_SQ_TEX_RESOURCE_WORD4_N&);
namespace gfxdk {

SurfaceSet S;

struct GuestLayout {
    std::vector<LatteAddrLib::AddrSurfaceInfo_OUT> info;
    std::vector<gfx::texture_levels::Level> levels;
};

uint64_t next_write_seq() {
    static uint64_t seq = 0;
    return ++seq;
}

namespace {
constexpr uint32_t kDim2D = 1, kDim2DArray = 5;

uint64_t recording() { return R.frame + 1; }  // the frame begin_commands opened
bool frame_retired(uint64_t f) { return f <= R.frame && frame_done(f); }

bool env_flag(const char* name, bool def) {
    const char* e = getenv(name);
    return e && *e ? *e != '0' : def;
}
bool color_compression() {
    static const bool on = [] {
        const bool v = env_flag("WWHD_DK_RT_COMPRESSION", true);
        LOG("[dk] color render targets: %s (WWHD_DK_RT_COMPRESSION)", v ? "hardware compression" : "no compression");
        return v;
    }();
    return on;
}
bool depth_compression() {
    static const bool on = [] {
        const bool v = env_flag("WWHD_DK_DEPTH_COMPRESSION", false);
        LOG("[dk] depth buffers: %s (WWHD_DK_DEPTH_COMPRESSION)", v ? "hardware compression" : "no compression");
        return v;
    }();
    return on;
}

std::string describe(const Surface* s) {
    char b[160];
    snprintf(b, sizeof b, "%08X %ux%u%s%u fmt 0x%X dim %u tile %u mips %u%s", s->addr, s->width, s->height,
             s->slices > 1 ? "x" : "", s->slices > 1 ? s->slices : 0, s->format, s->dim, s->tileMode, s->mips,
             s->isDepth ? " depth" : "");
    return b;
}

GuestLayout& layout(Surface* s) {
    if (!s->guest) {
        auto g = std::make_shared<GuestLayout>();
        g->info.resize(s->mips);
        g->levels.resize(s->mips);
        for (uint32_t level = 0; level < s->mips; level++) {
            LatteAddrLib::GX2CalculateSurfaceInfo(static_cast<Latte::E_GX2SURFFMT>(s->format), s->width, s->height,
                                                  s->slices, static_cast<Latte::E_DIM>(s->dim),
                                                  Latte::MakeGX2TileMode(static_cast<Latte::E_HWTILEMODE>(s->tileMode)),
                                                  0, level, &g->info[level]);
            // GX2 encodes the bank/pipe selection in *both* pointers. On macro-tiled
            // level 1 it must be removed from the address before hashing or reading.
            g->levels[level] = gfx::texture_levels::level(s->addr, s->mipAddr, s->format, s->width, s->height,
                                                         s->slices, s->dim, s->tileMode, s->swizzle, level);
        }
        s->guest = std::move(g);
    }
    return *s->guest;
}

using guest_texture::fnv;

// 64 words sampled per level (each is usually a cache miss): CPU changes show up within a few
// frames, periodic full checks catch the rest
uint64_t sparse_hash(Surface* s) {
    auto& g = layout(s);
    uint64_t h = 0xcbf29ce484222325ull;
    for (uint32_t level = s->addr ? 0u : 1u; level < s->mips; ++level) {
        if (level && !s->mipAddr) break;
        const auto* bytes = mem::ptr(g.levels[level].address);
        size_t size = size_t(g.info[level].surfSize), step = std::max<size_t>((size / 64) & ~size_t(7), 8);
        size_t offset = 0;
        for (; offset < size && size - offset >= 8; offset += step) {
            uint64_t value;
            memcpy(&value, bytes + offset, 8);
            h = (h ^ value) * 0x100000001b3ull;
        }
    }
    return h;
}

// the host size of one level: texels, layers (or 3D slices) and blocks
struct LevelGeom {
    uint32_t w, h, slices, bw, bh;
    size_t rowBytes, bytes;
};
LevelGeom level_geom(const Surface* s, uint32_t level) {
    LevelGeom g;
    const FormatInfo& f = s->fmt;
    g.w = std::max(s->width >> level, 1u);
    g.h = std::max(s->height >> level, 1u);
    g.slices = s->dim == (uint32_t)Latte::E_DIM::DIM_3D ? std::max(s->slices >> level, 1u) : s->slices;
    g.bw = f.compressed ? (g.w + 3) / 4 : g.w;
    g.bh = f.compressed ? (g.h + 3) / 4 : g.h;
    g.rowBytes = size_t(g.bw) * f.hostBytesPerBlock;
    g.bytes = g.rowBytes * g.bh * g.slices;
    return g;
}

// ---- fast detiling (round 45, WWHD_DK_FAST_DETILE, on unless 0). In thin tile modes the elements of an 8x8 micro
// tile sit at fixed offsets from the micro tile's first element (the micro tile is contiguous; its pipe, bank and
// macro tile are the same for all of it), so the address function runs once per micro tile instead of once per
// element (as Cemu's AddrLibFastDecode). The 64 offsets come from the address function itself (the first micro
// tile), and the first level decoded for each (tile mode, element size, depth layout) is checked element by element
// against the address function: a mismatch turns the fast path off for that combination (logged).
const bool g_fastDetile = [] {
    const char* e = getenv("WWHD_DK_FAST_DETILE");
    return !(e && *e == '0');
}();
bool thin_tile_mode(Latte::E_HWTILEMODE tm) {
    switch (uint32_t(tm)) {
    case 2: case 4: case 5: case 6: case 8: case 9: case 10: case 12: case 14: return true;  // 1D/2D/2B/3D/3B thin
    default: return false;
    }
}
enum class FastState : uint8_t { Unchecked, Good, Bad };
FastState g_fastState[32][17][2];  // [tile mode][bytes per element][depth layout]
uint64_t g_fastLevels = 0, g_slowLevels = 0;
inline void copy_element(uint8_t* dst, const uint8_t* src, uint32_t bytes) {
    switch (bytes) {
    case 1: *dst = *src; break;
    case 2: memcpy(dst, src, 2); break;
    case 4: memcpy(dst, src, 4); break;
    case 8: memcpy(dst, src, 8); break;
    case 16: memcpy(dst, src, 16); break;
    default: memcpy(dst, src, bytes); break;
    }
}

// guest level -> host rows of bw blocks (converted), written row by row to dst (write-only memory)
void decode_level(Surface* s, uint32_t level, uint8_t* dst) {
    const FormatInfo& f = s->fmt;
    auto& g = layout(s);
    const LevelGeom lg = level_geom(s, level);
    const auto& info = g.info[level];
    uint32_t pitch = level == 0 && s->pitch ? s->pitch : info.pitch, height = info.height;
    auto tm = (Latte::E_HWTILEMODE)info.hwTileMode;
    uint32_t bpp = f.bytesPerBlock * 8;
    // (an RGBA8 texture read as depth, RGBA8_DEPTH, keeps its color layout in guest memory)
    bool depthData = (s->isDepth && f.convert != Convert::RGBA8_DEPTH) || f.convert == Convert::D24_R32F;
    const uint32_t swizzle = g.levels[level].swizzle;
    uint32_t pipeSwizzle = (swizzle >> 8) & 1, bankSwizzle = (swizzle >> 9) & 3;
    static std::vector<uint8_t> row, converted;
    row.resize(size_t(lg.bw) * f.bytesPerBlock);
    converted.resize(lg.rowBytes);
    const uint8_t* src = mem::ptr(g.levels[level].address);
    const bool linear = tm == Latte::E_HWTILEMODE::TM_LINEAR_GENERAL || tm == Latte::E_HWTILEMODE::TM_LINEAR_ALIGNED;
    const bool macro = Latte::TM_IsMacroTiled(tm);
    const uint32_t bpb = f.bytesPerBlock;
    FastState* fast = uint32_t(tm) < 32 && bpb <= 16 ? &g_fastState[uint32_t(tm)][bpb][depthData] : nullptr;
    if (g_fastDetile && fast && *fast != FastState::Bad && thin_tile_mode(tm)) {
        const size_t rawRow = size_t(lg.bw) * bpb;
        static std::vector<uint8_t> band;
        band.resize(rawRow * 8);
        for (uint32_t z = 0; z < lg.slices; z++) {
            LatteAddrLib::CachedSurfaceAddrInfo ci;
            if (macro)
                LatteAddrLib::SetupCachedSurfaceAddrInfo(&ci, z, 0, bpp, pitch, height, lg.slices, 1, tm, depthData,
                                                         pipeSwizzle, bankSwizzle);
            auto ref = [&](uint32_t x, uint32_t y) {
                return macro ? LatteAddrLib::ComputeSurfaceAddrFromCoordMacroTiledCached(x, y, &ci)
                             : LatteAddrLib::ComputeSurfaceAddrFromCoordMicroTiled(x, y, z, bpp, pitch, height, tm, depthData);
            };
            uint32_t rel[64];
            const uint32_t base0 = ref(0, 0);
            for (uint32_t i = 0; i < 64; i++) rel[i] = ref(i & 7, i >> 3) - base0;
            if (*fast == FastState::Unchecked) {  // (once per combination) every element against the address function
                bool good = true;
                for (uint32_t y = 0; y < lg.bh && good; y++)
                    for (uint32_t x = 0; x < lg.bw && good; x++)
                        good = ref(x, y) == ref(x & ~7u, y & ~7u) + rel[(y & 7) * 8 + (x & 7)];
                *fast = good ? FastState::Good : FastState::Bad;
                LOG("[dk] fast detiling for tile mode %u, %u-byte elements%s: %s", uint32_t(tm), bpb,
                    depthData ? " (depth layout)" : "", good ? "checked, on" : "MISMATCH, off for this combination");
                if (!good) break;
            }
            for (uint32_t ty = 0; ty < lg.bh; ty += 8) {
                const uint32_t rows = std::min<uint32_t>(8, lg.bh - ty);
                for (uint32_t tx = 0; tx < lg.bw; tx += 8) {
                    const uint32_t cols = std::min<uint32_t>(8, lg.bw - tx);
                    const uint8_t* tile = src + ref(tx, ty);
                    for (uint32_t ry = 0; ry < rows; ry++) {
                        uint8_t* o = band.data() + ry * rawRow + size_t(tx) * bpb;
                        const uint32_t* r = rel + ry * 8;
                        for (uint32_t rx = 0; rx < cols; rx++) copy_element(o + rx * bpb, tile + r[rx], bpb);
                    }
                }
                for (uint32_t ry = 0; ry < rows; ry++) {
                    uint8_t* out = dst + (size_t(z) * lg.bh + ty + ry) * lg.rowBytes;
                    if (f.convert == Convert::NONE) memcpy(out, band.data() + ry * rawRow, lg.rowBytes);
                    else {
                        convert_row(f.convert, band.data() + ry * rawRow, converted.data(), lg.bw);
                        memcpy(out, converted.data(), lg.rowBytes);
                    }
                }
            }
        }
        if (*fast == FastState::Good) {
            g_fastLevels++;
            return;
        }
    }
    g_slowLevels++;
    for (uint32_t z = 0; z < lg.slices; z++) {
        LatteAddrLib::CachedSurfaceAddrInfo ci;
        if (macro)
            LatteAddrLib::SetupCachedSurfaceAddrInfo(&ci, z, 0, bpp, pitch, height, lg.slices, 1, tm, depthData, pipeSwizzle,
                                                     bankSwizzle);
        for (uint32_t y = 0; y < lg.bh; y++) {
            for (uint32_t x = 0; x < lg.bw; x++) {
                uint32_t off;
                if (linear)
                    off = LatteAddrLib::ComputeSurfaceAddrFromCoordLinear(x, y, z, 0, bpp, pitch, height, lg.slices);
                else if (!macro)
                    off = LatteAddrLib::ComputeSurfaceAddrFromCoordMicroTiled(x, y, z, bpp, pitch, height, tm, depthData);
                else
                    off = LatteAddrLib::ComputeSurfaceAddrFromCoordMacroTiledCached(x, y, &ci);
                memcpy(&row[x * f.bytesPerBlock], src + off, f.bytesPerBlock);
            }
            uint8_t* out = dst + (size_t(z) * lg.bh + y) * lg.rowBytes;
            if (f.convert == Convert::NONE) memcpy(out, row.data(), lg.rowBytes);
            else {
                convert_row(f.convert, row.data(), converted.data(), lg.bw);
                memcpy(out, converted.data(), lg.rowBytes);
            }
        }
    }
}

uint32_t level_address(GX2Surface* s, uint32_t level) {
    if (level == 0) return s->imagePtr;
    if (level == 1) return s->mipPtr;
    return s->mipPtr + s->mipOffset[level - 1];
}

// ---------------------------------------------------------------- upload staging
// Detiled uploads go through their own ring (not the frame's stream slice, which the draws need): 32 MiB
// of CPU-uncached memory, each range tagged with the frame that recorded its copy and reused once the GPU
// has finished that frame. A level transition can upload hundreds of small textures in one frame.
// Each DkMemBlock creates a separate GPU mapping, so pack overflow into pages, never a block per mip.
constexpr uint32_t kStagingSize = 32u << 20;
constexpr uint32_t kSpillSize = 8u << 20, kIdleSpillPages = 2, kIdleSpillFrames = 120;
constexpr uint32_t kStagingMax = UINT32_MAX & ~uint32_t(DK_MEMBLOCK_ALIGNMENT - 1);
struct StagingRange {
    uint32_t begin, end;
    uint64_t frame;
};
struct Staging {
    uint8_t* cpu = nullptr;
    DkGpuAddr gpu = 0;
};
struct StagingPage {
    DkMemBlock block = nullptr;
    Staging base{};
    uint64_t frame = 0;
    uint32_t capacity = 0, used = 0;

    bool create(uint32_t size) {
        // The driver can abort on a failed internal backing allocation. Reserve it ourselves first.
        void* storage = aligned_alloc(DK_MEMBLOCK_ALIGNMENT, size);
        if (!storage) return false;
        DkMemBlockMaker m;
        dkMemBlockMakerDefaults(&m, R.device, size);
        m.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
        m.storage = storage;
        block = dkMemBlockCreate(&m);
        if (block) {
            base = {static_cast<uint8_t*>(dkMemBlockGetCpuAddr(block)), dkMemBlockGetGpuAddr(block)};
            if (base.cpu == storage && base.gpu != DK_GPU_ADDR_INVALID) {
                capacity = size;
                return true;
            }
            dkMemBlockDestroy(block);
        }
        std::free(storage);
        *this = {};
        return false;
    }

    void release() {
        dkMemBlockDestroy(block);
        std::free(base.cpu);
        *this = {};
    }
};
StagingPage g_staging;
uint32_t g_stagingHead = 0;
std::deque<StagingRange> g_stagingUsed;
std::vector<StagingPage> g_spill;
struct StagingStats {
    uint64_t bytes = 0, pages = 0, waits = 0, waitNs = 0;
} g_stagingStats;
struct SpillFrame {
    uint64_t frame = 0, bytes = 0;
    uint32_t slices = 0, pages = 0, reused = 0;
} g_spillFrame;

void ring_retire() {
    while (!g_stagingUsed.empty() && frame_retired(g_stagingUsed.front().frame)) g_stagingUsed.pop_front();
    if (g_stagingUsed.empty()) g_stagingHead = 0;
}

void staging_retire() {
    ring_retire();
    if (g_spillFrame.slices && g_spillFrame.frame < recording()) {
        const auto& f = g_spillFrame;
        LOG("[dk] upload pool: frame %llu, %u slices, %llu bytes, %u pages, %u reused",
            (unsigned long long)f.frame, f.slices, (unsigned long long)f.bytes, f.pages, f.reused);
        g_spillFrame = {};
    }
    // Never reset a page merely because the CPU advanced to the next frame. Its DkCopyBuf
    // references can be consumed until the corresponding GPU fence signals.
    unsigned idle = 0;
    for (size_t i = 0; i < g_spill.size();) {
        auto& p = g_spill[i];
        if (p.used && frame_retired(p.frame)) p.used = 0;
        if (!p.used && (p.capacity != kSpillSize || recording() - p.frame > kIdleSpillFrames ||
                        idle >= kIdleSpillPages)) {
            p.release();
            p = g_spill.back();
            g_spill.pop_back();
            continue;
        }
        if (!p.used) ++idle;
        ++i;
    }
}

[[noreturn]] void staging_failed(uint32_t size) {
    LOG("[dk] upload pool: frame %llu, allocation failed, %u KiB", (unsigned long long)recording(), size >> 10);
    throw std::runtime_error("[dk] upload staging allocation failed");
}

Staging spill_alloc(uint32_t size) {
    auto& f = g_spillFrame;
    StagingPage* page = nullptr;
    for (auto& p : g_spill) {
        if (p.used && p.frame != recording()) continue;
        if (size > p.capacity - p.used) continue;
        // Fill a current page before claiming another retired one.
        if (!page || p.used) page = &p;
        if (p.used) break;
    }
    if (!page) {
        const uint32_t aligned = (size + DK_MEMBLOCK_ALIGNMENT - 1) & ~uint32_t(DK_MEMBLOCK_ALIGNMENT - 1);
        const uint32_t capacity = std::max(kSpillSize, aligned);
        LOG("[dk] upload pool: frame %llu, creating page %u, %u KiB",
            (unsigned long long)recording(), f.pages + 1, capacity >> 10);
        log_flush();  // only before a new GPU mapping, never for individual mips
        page = &g_spill.emplace_back();
        if (!page->create(capacity)) {
            g_spill.pop_back();
            staging_failed(capacity);
        }
        ++g_stagingStats.pages;
    } else if (!page->used) {
        ++f.reused;
    }
    if (!page->used) ++f.pages;
    f.frame = page->frame = recording();
    ++f.slices;
    f.bytes += size;
    const uint32_t at = page->used;
    page->used += size;
    return {page->base.cpu + at, page->base.gpu + at};
}

bool staging_fits(uint32_t size, uint32_t& at) {
    if (g_stagingUsed.empty()) {
        at = 0;
        return size <= kStagingSize;
    }
    const uint32_t tail = g_stagingUsed.front().begin;
    // head == tail with ranges in flight would read as an empty, unwrapped ring: a wrapped head stays
    // strictly below the tail (one byte short of full), so head >= tail always means "not wrapped"
    if (g_stagingHead >= tail) {
        if (g_stagingHead + size <= kStagingSize) {
            at = g_stagingHead;
            return true;
        }
        if (size < tail) {  // wrap: the end of the ring stays unused until the ranges before it retire
            at = 0;
            return true;
        }
        return false;
    }
    if (g_stagingHead + size < tail) {
        at = g_stagingHead;
        return true;
    }
    return false;
}

uint32_t staging_size(uint64_t bytes) {
    if (bytes > kStagingMax) throw std::runtime_error("[dk] upload exceeds GPU block size");
    return std::max((uint32_t(bytes) + 255u) & ~255u, 256u);  // a zero-size range would make head == tail
}

Staging staging_alloc(uint64_t bytes) {
    const uint32_t size = staging_size(bytes);
    if (!g_staging.block) {
        LOG("[dk] creating a memory block: upload staging ring, %u KiB", kStagingSize >> 10);
        log_flush();  // deko3d aborts when a creation fails
        if (!g_staging.create(kStagingSize)) staging_failed(kStagingSize);
    }
    g_stagingStats.bytes += size;
    if (size <= kStagingSize / 2) {
        const uint64_t start = now_ns();
        for (int waited = 0;; waited++) {
            ring_retire();
            uint32_t at;
            if (staging_fits(size, at)) {
                g_stagingUsed.push_back({at, at + size, recording()});
                g_stagingHead = at + size;
                if (waited) g_stagingStats.waitNs += now_ns() - start;
                return {g_staging.base.cpu + at, g_staging.base.gpu + at};
            }
            // This frame's own uploads fill the ring. It cannot retire while still recording.
            if (g_stagingUsed.front().frame >= recording()) break;
            // an earlier frame's uploads are still being copied by the GPU: wait for it
            if (!waited) g_stagingStats.waits++;
            if (waited == 25000)  // 5 s
                fatal("[dk] upload staging: the GPU has not finished frame %llu after 5 s (frame %llu waits to upload %u "
                      "bytes); deko3d queue %s", (unsigned long long)g_stagingUsed.front().frame,
                      (unsigned long long)recording(), size, dkQueueIsInErrorState(R.queue) ? "in an error state" : "fine");
            Stage stage("deko3d: waiting for the GPU (upload staging)");
            std::this_thread::sleep_for(std::chrono::microseconds(200));
        }
    }
    return spill_alloc(size);
}

// ---------------------------------------------------------------- transfer ordering
// The copy and 2D engines run beside the 3D engine: a transfer waits for everything recorded before it
// (draws may read or write the images involved) and everything after it waits for the transfer, with the
// texture cache invalidated. The barrier before is left out while nothing but transfers was recorded since
// the last one (draws and clears change the work counter; each frame starts with it unknown).
uint64_t g_clearWork = 0;
uint64_t g_transferWork = ~0ull;
uint64_t work_counter() { return R.drawCount + R.counts.draws + g_clearWork + R.stateEpoch; }
// (the barriers themselves: gpu_sync.cpp, dk_sync.h; uploads may share one, WWHD_DK_UPLOAD_BATCH)
void transfer_begin() { sync_transfer_begin(work_counter() != g_transferWork); }
void transfer_end() {
    sync_transfer_end();
    g_transferWork = work_counter();
}
void upload_begin(Surface* s) { sync_upload_begin(s, work_counter() != g_transferWork); }
void upload_end() {
    sync_upload_end();
    g_transferWork = work_counter();
}

// zcull: deko3d drops its data only when the bound depth target's address changes; contents a transfer
// wrote (or a new image at a reused address) make the draw path drop it (R.zcullEpoch, draw.cpp)
void depth_changed(const Surface* s) {
    if (s->fmt.depth) R.zcullEpoch++;
}

// ---------------------------------------------------------------- images
// the deko3d format of a view in the other format of an sRGB twin pair (srgb_twins: RGBA8 only)
DkImageFormat srgb_twin_format(DkImageFormat f) {
    return f == DkImageFormat_RGBA8_Unorm_sRGB ? DkImageFormat_RGBA8_Unorm : DkImageFormat_RGBA8_Unorm_sRGB;
}

DkImageType image_type(const Surface* s, DkImageType* viewType) {
    const auto dim = static_cast<Latte::E_DIM>(s->dim);
    const bool oneD = dim == Latte::E_DIM::DIM_1D || dim == Latte::E_DIM::DIM_1D_ARRAY;
    const bool cube = dim == Latte::E_DIM::DIM_CUBEMAP && s->slices % 6 == 0 && s->width == s->height;
    DkImageType type, view = DkImageType_None;
    if (dim == Latte::E_DIM::DIM_3D) type = DkImageType_3D;
    else if (cube) type = s->slices > 6 ? DkImageType_CubemapArray : DkImageType_Cubemap;
    else type = s->slices > 1 ? DkImageType_2DArray : DkImageType_2D;
    if (oneD) view = s->slices > 1 ? DkImageType_1DArray : DkImageType_1D;
    if (viewType) *viewType = view;
    return type;
}

uint32_t image_flags(const FormatInfo& f, DkImageType type, bool forRendering) {
    uint32_t flags = 0;
    if (type != DkImageType_3D && format_can_render(f.image)) flags |= DkImageFlags_UsageRender;
    if (type != DkImageType_3D && format_can_2d(f.image)) flags |= DkImageFlags_Usage2DEngine;
    if (forRendering && (flags & DkImageFlags_UsageRender) && (f.depth ? depth_compression() : color_compression()))
        flags |= DkImageFlags_HwCompression;
    return flags;
}

bool is_layered(DkImageType t) {
    return t == DkImageType_2DArray || t == DkImageType_Cubemap || t == DkImageType_CubemapArray;
}

// the image of s at pw x ph pixels (its mips and layers) and its default descriptor
void make_image(Surface* s, SurfaceImage& img, uint32_t pw, uint32_t ph) {
    if (s->fmt.image == DkImageFormat_None)
        throw std::runtime_error("[dk] unsupported GX2 surface format: " + describe(s));
    DkImageType viewType;
    img.type = image_type(s, &viewType);
    img.pw = pw;
    img.ph = ph;
    img.layers = img.type == DkImageType_3D ? 1 : s->slices;
    if (!pw || !ph || !s->slices || !s->mips || pw > 16384 || ph > 16384)
        throw std::runtime_error("[dk] surface with impossible dimensions: " + describe(s));
    DkImageLayoutMaker m;
    dkImageLayoutMakerDefaults(&m, R.device);
    m.type = img.type;
    m.flags = image_flags(s->fmt, img.type, s->renderTarget);
    m.format = s->fmt.image;
    m.dimensions[0] = pw;
    m.dimensions[1] = ph;
    m.dimensions[2] = img.type == DkImageType_3D        ? s->slices
                      : img.type == DkImageType_CubemapArray ? s->slices / 6
                      : img.type == DkImageType_Cubemap      ? 6
                                                             : s->slices;
    m.mipLevels = s->mips;
    image_tile_size_fix(m, s->fmt.compressed ? (ph + 3) / 4 : ph);
    if (m.flags & DkImageFlags_CustomTileSize) {
        static uint32_t fixed = 0;
        if (fixed++ < 16)
            LOG("[dk] image tile height: one GOB for %s (%ux%u; deko3d's default tile would corrupt level 0)%s",
                describe(s).c_str(), pw, ph, fixed == 16 ? " (no more of these lines)" : "");
    }
    img.flags = m.flags;
    img.format = m.format;
    dkImageLayoutInitialize(&img.layout, &m);
    const uint64_t size = dkImageLayoutGetSize(&img.layout);
    if (size >= (1ull << 31)) throw std::runtime_error("[dk] surface too large for the image heap: " + describe(s));
    img.mem = image_alloc(uint32_t(size), dkImageLayoutGetAlignment(&img.layout));
    dkImageInitialize(&img.image, &img.layout, img.mem.block, img.mem.offset);
    img.valid = true;
    depth_changed(s);
    DkImageView v;
    dkImageViewDefaults(&v, &img.image);
    v.type = viewType;
    img.imageId = image_descriptor_alloc();
    image_descriptor_write(img.imageId, v);
}

void free_image(SurfaceImage& img) {
    if (!img.valid) return;
    image_descriptor_free_later(img.imageId);
    for (auto& [key, id] : img.views) image_descriptor_free_later(id);
    img.views.clear();
    image_free_later(img.mem);
    img = SurfaceImage{};
}

// a view of one level of the image for transfers: layers (or 3D slices) addressed by the rectangle's z
DkImageView transfer_view(SurfaceImage& img, uint32_t level) {
    DkImageView v;
    dkImageViewDefaults(&v, &img.image);
    v.mipLevelOffset = uint8_t(level);
    return v;
}

// copy engine: same bytes per texel, no scaling (w, h: pixels of the images; compressed: texels)
void copy_image(Surface* src, uint32_t srcLevel, uint32_t srcLayer, Surface* dst, uint32_t dstLevel, uint32_t dstLayer,
                uint32_t w, uint32_t h, uint32_t layers) {
    DkImageView sv = transfer_view(src->img, srcLevel), dv = transfer_view(dst->img, dstLevel);
    // (dkCmdBufCopyImage takes compressed rectangles in blocks)
    if (src->fmt.compressed) {
        w = (w + 3) / 4;
        h = (h + 3) / 4;
    }
    // deko3d 0.5.0's dkCmdBufCopyImage ignores srcRect->z (source/dk_image.cpp: `srcZ = z`, only the
    // destination adds its rectangle's z), so the source layer is selected by the view's layerOffset and
    // the source rectangle starts at z 0. Only layered images take a layerOffset (deko3d rejects it on 3D
    // images), so a 3D image's slices > 0 cannot be read here.
    if (srcLayer && !is_layered(src->img.type)) {
        static int logged = 0;
        if (logged++ < 20)
            LOG("[dk] copy_image %s slice %u level %u -> %s skipped: the copy engine reads slice > 0 only from a layered "
                "image (this one is type %d)", describe(src).c_str(), srcLayer, srcLevel, describe(dst).c_str(),
                int(src->img.type));
        return;
    }
    if (srcLayer) sv.layerOffset = uint16_t(srcLayer);
    const DkImageRect sr = {0, 0, 0, w, h, layers}, dr = {0, 0, dstLayer, w, h, layers};
    dkCmdBufCopyImage(R.cmd, &sv, &sr, &dv, &dr, 0);
    depth_changed(dst);
}
}  // namespace

void create_surface_image(Surface* s) {
    const auto dim = static_cast<Latte::E_DIM>(s->dim);
    const bool threeD = dim == Latte::E_DIM::DIM_3D;
    const bool oneD = dim == Latte::E_DIM::DIM_1D || dim == Latte::E_DIM::DIM_1D_ARRAY;
    uint32_t maxDim = std::max({s->width, oneD ? 1u : s->height, threeD ? s->slices : 1u}), maxMips = 1;
    while (maxDim > 1) {
        maxDim >>= 1;
        ++maxMips;
    }
    s->mips = std::min(s->mips, maxMips);
    if (oneD) s->height = 1;
    if (threeD || s->mips != 1 || s->slices != 1 || oneD) s->scale = 1.0f;
    make_image(s, s->img, scaled_size(s->width, s->scale), scaled_size(s->height, s->scale));
}

void destroy_surface_image(Surface* s) {
    coffee_image::shadows.forget(s);
    forget_state();     // its views may be bound as render targets
    R.surfaceEpoch++;   // and its descriptors may be in the draw caches
    R.textureEpoch++;
    before_write(s);
    free_image(s->img);
    free_image(s->twin);
}

uint32_t sampled_view_id(Surface* s, const uint32_t* texWords) {
    if (!s || !s->img.valid) return null_image_id();
    Latte::LATTE_SQ_TEX_RESOURCE_WORD0_N w0;
    Latte::LATTE_SQ_TEX_RESOURCE_WORD1_N w1;
    Latte::LATTE_SQ_TEX_RESOURCE_WORD4_N w4;
    memcpy(static_cast<void*>(&w0), texWords, 4);
    memcpy(static_cast<void*>(&w1), texWords + 1, 4);
    memcpy(static_cast<void*>(&w4), texWords + 4, 4);
    // the words ask for the sRGB twin of the surface's format (srgb_twins): a view in that format
    const bool srgbView = srgb_twins(s->format, uint32_t(LatteTexture_ReconstructGX2Format(w1, w4)));
    DkImageType own;
    const DkImageType imageType = image_type(s, &own);
    if (own == DkImageType_None) own = imageType;  // the view type the default descriptor has
    const bool oneD = own == DkImageType_1D || own == DkImageType_1DArray, threeD = own == DkImageType_3D;
    DkImageType type = own;
    switch (w0.get_DIM()) {
    case Latte::E_DIM::DIM_1D: type = oneD ? DkImageType_1D : type; break;
    case Latte::E_DIM::DIM_1D_ARRAY: type = DkImageType_1DArray; break;
    case Latte::E_DIM::DIM_2D: case Latte::E_DIM::DIM_2D_MSAA:
        if (!threeD && !oneD) type = DkImageType_2D;
        break;
    case Latte::E_DIM::DIM_2D_ARRAY: case Latte::E_DIM::DIM_2D_ARRAY_MSAA:
        if (!threeD && !oneD) type = DkImageType_2DArray;
        break;
    case Latte::E_DIM::DIM_CUBEMAP:
        if (own == DkImageType_Cubemap || own == DkImageType_CubemapArray) type = own;
#ifdef NEXO_GENERIC
        // The Latte translator declares samplerCubeArray even for one cube.
        // Rendered cubes are backed by six square target layers per cube.
        if (own == DkImageType_Cubemap ||
            (own == DkImageType_2DArray && s->width == s->height && s->slices % 6 == 0))
            type = DkImageType_CubemapArray;
#endif
        break;
    default: break;
    }
    const uint32_t sel[4] = {uint32_t(w4.get_DST_SEL_X()), uint32_t(w4.get_DST_SEL_Y()), uint32_t(w4.get_DST_SEL_Z()),
                             uint32_t(w4.get_DST_SEL_W())};
    const bool identity = s->fmt.depth || (sel[0] == 0 && sel[1] == 1 && sel[2] == 2 && sel[3] == 3);
    uint64_t key = uint64_t(type) << 12 | uint64_t(srgbView) << 63;
#ifdef NEXO_GENERIC
    const auto range = gfx::texture_views::select(texWords, s->mips, s->img.layers);
    if (identity && type == own && !srgbView && range.whole(s->mips, s->img.layers)) return s->img.imageId;
    key |= range.key();
#else
    if (identity && type == own && !srgbView) return s->img.imageId;
#endif
    for (unsigned i = 0; i < 4; ++i) key |= uint64_t(s->fmt.depth ? i : sel[i] & 7) << (i * 3);
    if (auto it = s->img.views.find(key); it != s->img.views.end()) return it->second;
    static const DkImageSwizzle map[8] = {DkImageSwizzle_Red,  DkImageSwizzle_Green, DkImageSwizzle_Blue,
                                          DkImageSwizzle_Alpha, DkImageSwizzle_Zero, DkImageSwizzle_One,
                                          DkImageSwizzle_Zero, DkImageSwizzle_Zero};
    DkImageView v;
    dkImageViewDefaults(&v, &s->img.image);
    v.type = type;
#ifdef NEXO_GENERIC
    range.apply(v, s->mips, s->img.layers);
#endif
    if (srgbView) v.format = srgb_twin_format(s->fmt.image);
    if (!s->fmt.depth)
        for (int i = 0; i < 4; i++) v.swizzle[i] = map[sel[i] & 7];
    const uint32_t id = image_descriptor_alloc();
    image_descriptor_write(id, v);
    s->img.views.emplace(key, id);
    return id;
}

void target_view(Surface* s, uint32_t level, uint32_t layer, DkImageView* out, bool srgbView) {
    if (!s || !s->img.valid) throw std::runtime_error("[dk] render target without an image");
    if (!format_can_render(s->fmt.image))
        throw std::runtime_error("[dk] render target format cannot render: " + describe(s));
    dkImageViewDefaults(out, &s->img.image);
    if (srgbView) out->format = srgb_twin_format(s->fmt.image);
    out->mipLevelOffset = uint8_t(std::min(level, s->mips - 1));
    if (s->img.type == DkImageType_3D) {
        if (layer) throw std::runtime_error("[dk] rendering into slice " + std::to_string(layer) + " of a 3D surface: " + describe(s));
    } else if (is_layered(s->img.type)) {
        out->type = DkImageType_2D;  // one layer
        out->layerOffset = uint16_t(std::min(layer, s->img.layers - 1));
    }
}

// ---------------------------------------------------------------- uploads
void upload_surface(Surface* s) {
    if (!s || !s->img.valid || s->gpuWritten) return;
    // Streaming games can populate the mip chain before attaching level 0.
    // Keep the original level numbers in the GPU image and never touch an
    // absent base in either hash, the detiler or the transfer commands.
    const uint32_t first = s->addr ? 0u : 1u;
    const uint32_t levels = s->mipAddr ? s->mips : 1;
    if (first >= levels) return;
    if (s->lastCheckedFrame == R.frame) return;
    s->lastCheckedFrame = R.frame;
    // Textures the game changes without GX2Invalidate are found by sampling: every frame for one that
    // changed in the last 64 frames, else every 4th frame. Invalidated ones (dirty) are checked fully
    // at once, and every texture fully every 256 frames. The schedule is staggered by a hash of the
    // address (gfx/gl: staggering by address bits made many come due in the same frame).
    const uint64_t phase = R.frame + (((s->addr ? s->addr : s->mipAddr) * 0x9E3779B1u) >> 20);
    bool full = s->dirty || !s->dataSize || (phase & 255) == 0;
    if (!full && R.frame - s->changedFrame >= 64 && (phase & 3) != 0) return;
    ScopedTime timer{R.perf.uploadNs};
    uint64_t sparse = sparse_hash(s);
    if (!full && sparse == s->sparseHash) return;
    auto& g = layout(s);
    uint64_t hash = 1469598103934665603ull;
    for (uint32_t level = first; level < levels; ++level)
        hash = (hash ^ fnv(mem::ptr(g.levels[level].address), size_t(g.info[level].surfSize))) * 1099511628211ull;
    s->sparseHash = sparse;
    if (s->dirty) {
        if (guest_texture::reuse_invalidated(*s, S, hash)) return;
    } else if (s->dataSize && hash == s->contentHash) return;
    // Reserve and decode the entire mip chain before touching its destination. On any failure
    // the next draw must retry, even in this frame, rather than accepting a partially updated image.
    guest_texture::discard(*s);
    uint64_t bytes = 0;
    for (uint32_t level = first; level < levels; ++level) {
        const auto n = level_geom(s, level).bytes;
        if (n) bytes += staging_size(n);
    }
    const Staging st = staging_alloc(bytes);
    uint32_t offset = 0;
    for (uint32_t level = first; level < levels; ++level) {
        const auto n = level_geom(s, level).bytes;
        if (!n) continue;
        decode_level(s, level, st.cpu + offset);
        offset += staging_size(n);
    }
    R.perf.uploads++;
    before_write(s);
    // a scaled render target (its first contents, or a CPU copy into it): the guest data at the guest size,
    // then resampled to the internal resolution (gfx/gl)
    const float scale = s->scale;
    if (scale != 1.0f) rescale_surface(s, 1.0f, false);
    upload_begin(s);
    offset = 0;
    for (uint32_t level = first; level < levels; ++level) {
        const LevelGeom lg = level_geom(s, level);
        if (!lg.bytes) continue;
        DkImageView v = transfer_view(s->img, level);
        const DkCopyBuf src = {st.gpu + offset, uint32_t(lg.rowBytes), uint32_t(lg.rowBytes * lg.bh)};
        const DkImageRect rect = {0, 0, 0, lg.w, lg.h, lg.slices};
        dkCmdBufCopyBufferToImage(R.cmd, &src, &v, &rect, 0);
        offset += staging_size(lg.bytes);
        R.perf.uploadBytes += lg.bytes;
    }
    upload_end();
    depth_changed(s);
    s->dataSize = uint32_t(g.info[first].surfSize);
    s->sparseHash = sparse;
    s->contentHash = hash;
    note_write(s);
    s->dirty = false;
    s->lastCheckedFrame = R.frame;
    s->changedFrame = R.frame;
    if (scale != 1.0f) rescale_surface(s, scale, true);
}

// dk_capture.h: level 0, layer 0 of the guest data as upload_surface stages it, for a capture's upload picture
bool capture_upload_data(Surface* s, std::vector<uint8_t>& out, bool& changed) {
    if (!s || !s->addr || !s->img.valid || s->gpuWritten || s->fmt.image == DkImageFormat_None) return false;
    const LevelGeom lg = level_geom(s, 0);
    if (!lg.bytes) return false;
    std::vector<uint8_t> all(lg.bytes);
    decode_level(s, 0, all.data());
    out.assign(all.begin(), all.begin() + ptrdiff_t(lg.rowBytes * lg.bh));
    // upload_surface's hash of the guest data (every level it uploads)
    auto& g = layout(s);
    const uint32_t levels = s->mipAddr ? s->mips : 1;
    uint64_t hash = 1469598103934665603ull;
    for (uint32_t level = 0; level < levels; ++level)
        hash = (hash ^ fnv(mem::ptr(g.levels[level].address), size_t(g.info[level].surfSize))) * 1099511628211ull;
    changed = hash != s->contentHash;
    return true;
}

// ---------------------------------------------------------------- internal resolution
// As gfx/gl: render targets the shape of the screen (1280x720 and its reductions down to 640x360; 320x180 and below
// stay at the guest size, screen_shaped below; not the
// GamePad's 854x480 ones, shadow maps, mip chains or arrays) get res_scale() x their guest size. Shaders sample
// with normalized coordinates and draws scale their viewport and scissor (draw.cpp), so they render the same
// picture at fewer (or more) pixels; uf_fragCoordScale / uf_texNScale give programs that need them the factors.
// A surface takes a new scale the next time it is looked up as a render target (its contents resampled by the
// 2D engine), and the guest size again while guest data is uploaded to it. The TV picture's buffer keeps its
// other image (twin): the HUD goes to a full-resolution one (draw.cpp) and the next frame's scene back.
namespace {
std::atomic<float> g_resRequested{[] {
    const char* e = getenv("WWHD_RES_SCALE");
    float f = e ? float(atof(e)) : 1.0f;
    return f > 0 ? std::clamp(f, 0.5f, 2.0f) : 1.0f;
}()};
std::atomic<float> g_shadowRequested{[] {
    // the default is the game's own size (1): half size gives +5-7% fps in the busiest views, but straight shadow
    // edges turn wavy (seen in handheld play, 2026-10-23), so it is the player's choice (Picture tab, Fast)
    const char* e = getenv("WWHD_SHADOW_SCALE");
    float f = e ? float(atof(e)) : 1.0f;
    return f > 0 ? std::clamp(f, 0.5f, 2.0f) : 1.0f;
}()};
float g_shadowFrame = g_shadowRequested.load();  // latched at a frame's start with the resolution
float g_resFrame = g_resRequested.load();
std::atomic<float> g_resShown{g_resFrame};
bool screen_shaped(const Surface* s) {
    if (s->fmt.compressed || s->mips > 1 || s->slices > 1 || s->width < 32 || s->img.type != DkImageType_2D) return false;
    if (!format_can_2d(s->fmt.image)) return false;  // (its contents could not be resampled: kept at the guest size)
    // 320x180 and its reductions (the bloom chain and the other small passes) stay at the guest size: with dynamic
    // resolution at 0.75-0.9 the bloom covered only that share of the screen, the rest kept older levels (a green
    // band on the right with grass close to the camera, or a quarter of the screen without bloom; issue #32). The
    // exact step that misses the scale was not found (no image overlap, no freed image in use, no mixed-scale draw);
    // these targets are a few hundred KB, so scaling them saved next to nothing
    if (s->width <= 320) return false;
    for (uint32_t w = 854, h = 480; w >= 32; w >>= 1, h >>= 1)
        if ((s->width == w || s->width == w + 1) && s->height == h) return false;
    float r = float(s->width) * 9.0f / (float(s->height) * 16.0f);
    return r > 0.97f && r < 1.03f;
}
// the 1024x1024 depth shadow maps (format 0x005), rendered at the test's own scale (g_shadowFrame)
bool is_shadow_map(const Surface* s) {
    // Launcher profiles use the observed comparison/attachment history instead.
    // In particular, keep contents when returning a mixed-use buffer to 1x.
    if (coffee_image::shadows.enabled) return false;
    return s->renderTarget && s->isDepth && s->format == 5 && s->width == 1024 && s->height == 1024 && s->slices <= 3 &&
           s->mips <= 1;  // (the three maps are the slices of one array)
}
float wanted_scale(const Surface* s) {
    if (coffee_image::shadows.candidate(s))
        return coffee_image::shadows.active(s) ? s->scale : 1.f;
    if (is_shadow_map(s)) return g_shadowFrame;
    if (s->img.valid) return s->hudFull ? 1.0f : s->scalable ? g_resFrame : 1.0f;
    if (g_resFrame == 1.0f) return 1.0f;
    // before its image exists: a 2D one unless the description says otherwise
    Surface t;
    t.width = s->width;
    t.height = s->height;
    t.mips = s->mips;
    t.slices = s->slices;
    t.fmt = s->fmt;
    const auto dim = static_cast<Latte::E_DIM>(s->dim);
    t.img.type = dim == Latte::E_DIM::DIM_2D || dim == Latte::E_DIM::DIM_2D_MSAA ? DkImageType_2D : DkImageType_3D;
    return screen_shaped(&t) ? g_resFrame : 1.0f;
}

// Images a rescale let go, kept for the next rescale to the same size and kind (gfx/gl's texture pool):
// dynamic resolution steps back and forth between a few factors, and a whole render-target set at once is
// many allocations. Up to 64 MB, the least recently released go first; one unused for 600 frames goes.
struct PooledImage {
    SurfaceImage img;
    uint64_t released, frame;  // release order; R.frame when released
};
std::vector<PooledImage> g_pool;
size_t g_poolBytes = 0;
uint64_t g_poolClock = 0;
constexpr size_t kPoolLimit = size_t(64) << 20;
constexpr uint64_t kPoolFrames = 600;
int g_allocBudget = 4;  // new images a rescale may allocate this frame (the rest wait, latch_res_scale)
void pool_delete(PooledImage& p) {
    g_poolBytes -= p.img.mem.size;
    free_image(p.img);  // (descriptors and memory return once the GPU is done with this frame)
}
// a kept image for s at w x h: same format, flags and size (2D, one level, one layer)
int pool_find(const Surface* s, uint32_t w, uint32_t h) {
    const uint32_t flags = image_flags(s->fmt, DkImageType_2D, s->renderTarget);
    for (size_t i = 0; i < g_pool.size(); i++) {
        const SurfaceImage& p = g_pool[i].img;
        if (p.pw == w && p.ph == h && p.flags == flags && p.format == s->fmt.image && p.type == DkImageType_2D &&
            p.layers == 1)
            return int(i);
    }
    return -1;
}
void pool_release(SurfaceImage&& img) {
    if (!img.valid) return;
    g_pool.push_back({std::move(img), ++g_poolClock, R.frame});
    img = SurfaceImage{};
    g_poolBytes += g_pool.back().img.mem.size;
    while (g_poolBytes > kPoolLimit && !g_pool.empty()) {
        auto oldest = std::min_element(g_pool.begin(), g_pool.end(),
                                       [](const PooledImage& a, const PooledImage& b) { return a.released < b.released; });
        pool_delete(*oldest);
        g_pool.erase(oldest);
    }
}
// whether giving s that scale needs a new image (neither its twin nor a kept one fits)
bool needs_allocation(const Surface* s, float scale) {
    if (s->twin.valid && s->twinScale == scale) return false;
    return pool_find(s, scaled_size(s->width, scale), scaled_size(s->height, scale)) < 0;
}
// the old picture resampled into the new image (2D engine; linear for float color, else nearest)
void resample(Surface* s, SurfaceImage& from, SurfaceImage& to) {
    if (!format_can_2d(s->fmt.image)) {
        static int logged = 0;
        if (logged++ < 10)
            LOG("[dk] rescale of %s: format 0x%X has no 2D-engine path, contents not kept", describe(s).c_str(), s->format);
        return;
    }
    transfer_begin();
    DkImageView sv, dv;
    dkImageViewDefaults(&sv, &from.image);
    dkImageViewDefaults(&dv, &to.image);
    const DkImageRect sr = {0, 0, 0, from.pw, from.ph, 1}, dr = {0, 0, 0, to.pw, to.ph, 1};
    const bool linear = !s->fmt.depth && s->fmt.kind == FormatInfo::FLOAT;
    dkCmdBufBlitImage(R.cmd, &sv, &sr, &dv, &dr, linear ? DkBlitFlag_FilterLinear : DkBlitFlag_FilterNearest, 0);
    transfer_end();
}
}  // namespace

bool fit_scale(Surface* s, bool keepContents, bool force) {
    if (!s || !s->renderTarget || !s->img.valid) return true;
    const float want = wanted_scale(s);
    if (want == s->scale) return true;
    if (!force && needs_allocation(s, want)) {
        if (g_allocBudget <= 0) return false;  // a later frame (or a draw that needs it now)
        g_allocBudget--;
    }
    if (is_shadow_map(s)) LOG("[dk] shadow map %08X: %.2f -> %.2f (%ux%u image)", s->addr, double(s->scale), double(want), unsigned(1024 * want), unsigned(1024 * want));
    rescale_surface(s, want, keepContents, s == S.tvSource || s == S.drcSource);
    return true;
}

bool scale_settled(const Surface* s) {
    return !s || !s->renderTarget || !s->img.valid || wanted_scale(s) == s->scale;
}

float res_scale() { return g_resFrame; }
float requested_res_scale() { return g_resRequested.load(std::memory_order_relaxed); }
float res_scale_shown() { return g_resShown.load(std::memory_order_relaxed); }
float shadow_scale() { return g_shadowRequested.load(std::memory_order_relaxed); }
void set_shadow_scale(float scale) {
    const float f = std::clamp(scale, 0.5f, 2.0f);
    if (g_shadowRequested.exchange(f) != f) LOG("[dk] shadow map scale %.2f (from the next frame)", double(f));
}
void set_res_scale(float scale) { g_resRequested.store(std::clamp(scale, 0.5f, 2.0f), std::memory_order_relaxed); }
size_t rescale_pool_bytes() { return g_poolBytes; }

void latch_res_scale() {
    static bool logged = false;
    if (!logged) {
        logged = true;
        LOG("[dk] internal resolution: %.2f (WWHD_RES_SCALE, 0.5..2) for screen-shaped render targets; the HUD at full "
            "resolution when it is lower; rescaled images kept up to %zu MiB", double(g_resFrame), kPoolLimit >> 20);
    }
    // test aid: WWHD_RES_SCALE_AT=frame:factor,... switches the factor after those frames (gfx/gl)
    static const std::vector<std::pair<uint64_t, float>> at = [] {
        std::vector<std::pair<uint64_t, float>> v;
        if (const char* e = getenv("WWHD_RES_SCALE_AT"))
            for (char* p = const_cast<char*>(e); *p;) {
                uint64_t f = strtoull(p, &p, 10);
                if (*p++ != ':') break;
                v.push_back({f, float(strtod(p, &p))});
                while (*p == ',') p++;
            }
        return v;
    }();
    for (auto& [f, v] : at)
        if (R.frame == f) set_res_scale(v);
    g_allocBudget = 4;
    // kept images unused for kPoolFrames go (one a frame)
    for (size_t i = 0; i < g_pool.size(); i++)
        if (R.frame - g_pool[i].frame > kPoolFrames) {
            pool_delete(g_pool[i]);
            g_pool.erase(g_pool.begin() + long(i));
            break;
        }
    if (const float sw = g_shadowRequested.load(std::memory_order_relaxed); sw != g_shadowFrame) {
        g_shadowFrame = sw;
        R.surfaceEpoch++;  // the shadow maps take the new scale at their next use
    }
    const float want = g_resRequested.load(std::memory_order_relaxed);
    if (want == g_resFrame) return;
    LOG("[dk] internal resolution %.2f -> %.2f from frame %llu", double(g_resFrame), double(want),
        (unsigned long long)R.frame + 2);
    g_resFrame = want;
    g_resShown.store(want, std::memory_order_relaxed);
    R.surfaceEpoch++;  // render-target lookups again: each takes the new scale at its next use
}

void rescale_surface(Surface* s, float scale, bool keepContents, bool keepOld) {
    if (!s->img.valid || s->scale == scale) return;
    // (never scaled; the shadow maps' array is, without its contents: it is drawn anew every frame)
    if (!is_shadow_map(s) && (s->img.type != DkImageType_2D || s->mips != 1 || s->img.layers != 1)) return;
    before_write(s);
    SurfaceImage old = std::move(s->img);
    s->img = SurfaceImage{};
    const float oldScale = s->scale;
    if (s->twin.valid && s->twinScale == scale) {  // the kept image of that scale
        s->img = std::move(s->twin);
        s->twin = SurfaceImage{};
        s->scale = scale;
    } else {
        pool_release(std::move(s->twin));  // a twin of another scale (if any): kept for later
        s->twin = SurfaceImage{};
        s->scale = scale;
        const uint32_t w = scaled_size(s->width, scale), h = scaled_size(s->height, scale);
        if (const int i = pool_find(s, w, h); i >= 0) {
            s->img = std::move(g_pool[size_t(i)].img);
            g_poolBytes -= s->img.mem.size;
            g_pool.erase(g_pool.begin() + i);
            R.perf.poolHits++;
        } else {
            try {
                make_image(s, s->img, w, h);
            } catch (...) {  // (this fork) the image heap full: the surface keeps its image and scale
                s->img = std::move(old);
                s->scale = oldScale;
                throw;
            }
        }
    }
    if (keepContents && !is_shadow_map(s)) resample(s, old, s->img);
    if (keepOld) {
        s->twin = std::move(old);
        s->twinScale = oldScale;
    } else
        pool_release(std::move(old));
    depth_changed(s);
    R.surfaceEpoch++;  // views and lookups cached by the draws
    R.textureEpoch++;  // render targets bound again
    R.perf.rescales++;
    if (g_traceFrame)
        trace_event("rescale %s %.2f -> %.2f (%ux%u)%s", trace_name(s).c_str(), double(oldScale), double(scale), s->img.pw,
                    s->img.ph, keepContents ? ", contents kept" : "");
}

// ---------------------------------------------------------------- edge smoothing before the HUD (issue #21)
// At full resolution the FXAA pass needs a second image of the TV buffer's size: kept while FXAA is on and the
// full-resolution path uses it (surfaces_frame_start frees it when FXAA is turned off, or after kFxaaImageIdle
// frames without that path: below internal resolution 1 the pass draws into the buffer's own full-size image), and
// swapped with the buffer's image after each pass, so no copy back is needed. surface_memory counts it.
namespace {
SurfaceImage g_fxaaImage;
uint64_t g_fxaaImageUsed = 0;  // the last frame the full-resolution path used it
constexpr uint64_t kFxaaImageIdle = 300;
}  // namespace

bool fxaa_scene(Surface* s) {
    static uint64_t doneFrame = ~0ull, noImageUntil = 0;
    if (!s || !s->img.valid || doneFrame == R.frame) return false;
    // tried once a frame, even when it fails: a later HUD draw must not filter the HUD already drawn
    doneFrame = R.frame;
    // what the shader decides edges on: the samples are linear light when the image decodes sRGB, or when the
    // present pass encodes them (an sRGB TV format)
    const bool linear = s->fmt.srgb || R.tvSrgb.load(std::memory_order_relaxed);
    before_write(s);
    if (s->scale < 1.0f) {
        // the full-size image the HUD switch would make, filled through FXAA instead of the 2D engine's upscale
        s->hudFull = true;
        rescale_surface(s, 1.0f, false, true);
        if (s->scale != 1.0f || !s->twin.valid) return false;
        if (!fxaa_pass(s->twin, s->img, linear)) {
            resample(s, s->twin, s->img);
            return false;
        }
    } else {
        SurfaceImage& t = g_fxaaImage;
        if (t.valid && (t.pw != s->img.pw || t.ph != s->img.ph || t.format != s->img.format || t.flags != s->img.flags))
            free_image(t);
        if (!t.valid) {
            if (R.frame < noImageUntil) return false;
            try {
                make_image(s, t, s->img.pw, s->img.ph);
            } catch (const std::exception& e) {  // (the image heap full: no FXAA for 300 frames, then a new try)
                noImageUntil = R.frame + 300;
                static int logged = 0;
                if (logged++ < 4) LOG("[dk] FXAA: no image for %s (%s): 300 frames without it", describe(s).c_str(), e.what());
                return false;
            }
            LOG("[dk] FXAA: an image of %ux%u for the TV picture (%s)", t.pw, t.ph, describe(s).c_str());
        }
        g_fxaaImageUsed = R.frame;
        if (!fxaa_pass(s->img, t, linear)) return false;
        std::swap(s->img, t);
        R.surfaceEpoch++;  // views and lookups cached by the draws
        R.textureEpoch++;  // render targets bound again
    }
    // the pass wrote the buffer: a later draw that samples it gets the barrier it needs (dk_sync.h). Its read needs
    // no mark: fxaa_pass's own barrier comes before it, and the image it read (g_fxaaImage, or the twin below 1) is
    // not drawn into again this frame (the next FXAA pass, or the next frame's scene once the HUD switch's full
    // size ends at the frame start, come after the frame-start barrier; rescales are transfers, with their own).
    // A read mark would give the first HUD draw a write-after-read barrier it does not need.
    s->syncWrite = sync_epoch();
    R.perf.fxaaPasses++;
    return true;
}

// ---------------------------------------------------------------- eviction (issue #11, docs/texture-eviction-plan.md)
// Surfaces are never removed (pointers to them live in the draw caches, the capture notes, GuestRanges...), but the
// image of a texture nothing draws with any more is: one the GPU never wrote and that was never a render target holds
// only what upload_surface copied from guest memory, so the next lookup makes it again from there (revive). Without
// this every place visited stayed in the image heap until a new 64 MiB chunk no longer fit and deko3d ended the game.
// - under memory pressure (image_alloc found no room): the least recently used ones idle for at least
//   WWHD_DK_TEX_PRESSURE_FRAMES (150), before a new chunk is added
// - when idle for WWHD_DK_TEX_IDLE_FRAMES (9000, ~5 min; 0: never), checked every 300 frames
namespace {
uint64_t env_frames(const char* name, uint64_t def) {
    const char* e = getenv(name);
    return e && *e ? strtoull(e, nullptr, 10) : def;
}
std::atomic<uint64_t> g_idleFrames{env_frames("WWHD_DK_TEX_IDLE_FRAMES", 9000)};
std::atomic<bool> g_evictNow{false};  // the debug server's "evict now"
std::atomic<uint64_t> g_evictOut{0}, g_evictRestores{0};  // (for texture_eviction_report)
const uint64_t g_pressureFrames = std::max<uint64_t>(env_frames("WWHD_DK_TEX_PRESSURE_FRAMES", 150), kFrames + 1);
struct EvictStats {
    uint64_t idle = 0, idleBytes = 0, pressure = 0, pressureBytes = 0, restores = 0, out = 0;
} g_evict;

// its image can go: guest memory holds everything in it, and no frame the GPU has not finished uses it (its memory
// returns to the heap at once)
bool evictable(const Surface* s, uint64_t minIdle) {
    if (!s->img.valid || s->gpuWritten || s->renderTarget || s->scale != 1.0f || s->twin.valid || s->writebackPending)
        return false;
    if (s == S.tvSource || s == S.scanSrc) return false;
    return frame_retired(s->useFrame) && R.frame + 1 - s->useFrame >= minIdle;
}

size_t evict_surface(Surface* s) {
    const size_t bytes = s->img.mem.size;
    image_descriptor_free_later(s->img.imageId);
    for (auto& [key, id] : s->img.views) image_descriptor_free_later(id);
    image_free_now(s->img.mem);
    s->img = SurfaceImage{};
    s->evicted = true;
    // the next upload reads the guest data in full
    guest_texture::discard(*s);
    g_evict.out++;
    R.surfaceEpoch++;  // lookups and views cached by the draws
    R.textureEpoch++;
    return bytes;
}

// an evicted surface looked up again: its image made again and the guest data uploaded (also when the lookup is for
// rendering or a copy's destination: what was there before is kept, as without eviction)
// (this fork) a kept helper surface (a copy, a chain, a scan copy) whose image cannot be made (the image heap full)
// is dropped again, so the next call makes it anew instead of using a surface without an image
void create_surface_image_or_reset(std::unique_ptr<Surface>& s) {
    try {
        create_surface_image(s.get());
    } catch (...) {
        s.reset();
        throw;
    }
}

void revive(Surface* s) {
    create_surface_image(s);  // (first: may throw, the image heap full; the surface stays evicted)
    s->evicted = false;
    g_evict.out--;
    g_evict.restores++;
    upload_surface(s);
}

// a surface a lookup returns: in use this frame
Surface* found(Surface* s) {
    if (s->evicted) revive(s);
    s->useFrame = R.frame + 1;
    return s;
}

void evict_idle() {
    const bool now = g_evictNow.exchange(false, std::memory_order_relaxed);
    const uint64_t idle = now ? kFrames + 1 : g_idleFrames.load(std::memory_order_relaxed);
    g_evictOut.store(g_evict.out, std::memory_order_relaxed);
    g_evictRestores.store(g_evict.restores, std::memory_order_relaxed);
    if (!now && (!idle || R.frame % 300)) return;
    uint64_t n = 0, bytes = 0;
    for (Surface* s : S.list)
        if (evictable(s, idle)) {
            bytes += evict_surface(s);
            n++;
        }
    g_evict.idle += n;
    g_evict.idleBytes += bytes;
    if (now) LOG("[dk] evict now: %llu textures (%.1f MiB)", (unsigned long long)n, double(bytes) / 1048576.0);
}
}  // namespace

bool image_heap_pressure(uint32_t bytes, uint64_t minIdle) {
    if (!minIdle) minIdle = g_pressureFrames;
    std::vector<Surface*> c;
    for (Surface* s : S.list)
        if (evictable(s, minIdle)) c.push_back(s);
    static int logged = 0;
    if (c.empty()) {
        if (logged++ < 20)
            LOG("[dk] image heap full for %u KiB and no texture unused for %llu frames to evict%s", bytes >> 10,
                (unsigned long long)minIdle, minIdle == g_pressureFrames ? ": a new chunk" : "");
        return false;
    }
    std::sort(c.begin(), c.end(), [](const Surface* a, const Surface* b) { return a->useFrame < b->useFrame; });
    // about twice the request at once: the freed ranges need not be next to each other
    const uint64_t want = std::max<uint64_t>(uint64_t(bytes) * 2, 8u << 20);
    uint64_t freed = 0, n = 0;
    for (Surface* s : c) {
        freed += evict_surface(s);
        n++;
        if (freed >= want) break;
    }
    g_evict.pressure += n;
    g_evict.pressureBytes += freed;
    if (logged++ < 200)
        LOG("[dk] image heap full for %u KiB: %llu textures evicted (%.1f MiB, unused for %llu frames or more; %zu could "
            "go)", bytes >> 10, (unsigned long long)n, double(freed) / 1048576.0,
            (unsigned long long)(R.frame + 1 - c[n - 1]->useFrame), c.size());
    return true;
}

// ---------------------------------------------------------------- lookup
// A CPU upload has a cached address map. The game can reuse the same allocation
// for a texture with a different layout or move just its mip chain.
bool same_upload_layout(const Surface* s, const SurfaceDesc& d) {
    return s->dim == d.dim && s->tileMode == d.tileMode && s->pitch == d.pitch && s->swizzle == d.swizzle &&
           s->mips == std::max(d.mips, 1u) && (s->mips == 1 || s->mipAddr == d.mipAddr);
}

Surface* find_or_create_surface(const SurfaceDesc& d, bool forRendering) {
    // Index sparse textures by their chain. Never alias that allocation to a
    // render target or to a full texture whose image happens to start there.
    if (!d.addr && (forRendering || !d.mipAddr || d.mips <= 1)) return nullptr;
    const uint32_t key = d.addr ? d.addr : d.mipAddr;
    auto range = S.byAddr.equal_range(key);
    Surface *exact = nullptr, *rendered = nullptr, *floatDepth = nullptr;
    auto score = [&](Surface* s) { return std::make_tuple(s->width == d.width && s->height == d.height, s->slices == d.slices, s->writeSeq); };
    auto consider = [&](Surface* s) { if (!rendered || score(s) > score(rendered)) rendered = s; };
    for (auto it = range.first; it != range.second; ++it) {
        auto* s = it->second.get();
        if (s->addr != d.addr) continue;
        if (!forRendering && s->isDepth && !d.isDepth && s->gpuWritten && s->width == d.width && s->height == d.height) {
            consider(s);
            // GX2's D32_FLOAT and R32_FLOAT share format 0x80E. Track that
            // precise alias separately from the looser depth fallback.
            if (d.format == 0x80E && s->format == d.format && s->dim == d.dim && s->slices == d.slices &&
                s->mips == 1 && d.mips == 1 && (!floatDepth || s->writeSeq > floatDepth->writeSeq))
                floatDepth = s;
        }
        if (s->isDepth != d.isDepth) continue;
        if (forRendering && s->img.type == DkImageType_3D) continue;  // (a 3D color buffer renders into layers)
        if (s->width == d.width && s->height == d.height && (s->format == d.format || srgb_twins(s->format, d.format)) &&
            s->slices == d.slices &&
            (forRendering || s->gpuWritten || same_upload_layout(s, d))) {
            if (forRendering) {
                found(s);  // (an evicted texture comes back as it was made: before it is a render target)
                s->renderTarget = true;
                return s;
            }
            if (!exact || s->writeSeq > exact->writeSeq) exact = s;
        } else if (!forRendering && s->gpuWritten && (s->format & 0x3f) == (d.format & 0x3f))
            consider(s);
    }
    // A previous color write does not pin the sampled image after the
    // same storage was written as depth. Rendering still binds its own view.
    if (exact && exact->gpuWritten && exact->mips == 1 && exact->dim == d.dim &&
        floatDepth && floatDepth->writeSeq > exact->writeSeq) {
        static bool logged = false;
        if (!logged) {
            logged = true;
            LOG("[scene] depth alias selected");
        }
        return found(floatDepth);
    }
    if (exact && (exact->gpuWritten || !rendered || exact->writeSeq > rendered->writeSeq)) return found(exact);
    if (rendered) return found(rendered);
    if (exact) return found(exact);
    auto s = std::make_unique<Surface>();
    s->addr = d.addr;
    s->mipAddr = d.mipAddr;
    s->width = std::max(d.width, 1u);
    s->height = std::max(d.height, 1u);
    s->slices = std::max(d.slices, 1u);
    s->pitch = d.pitch;
    s->mips = forRendering ? 1 : std::max(d.mips, 1u);
    s->format = d.format;
    s->dim = d.dim;
    s->tileMode = d.tileMode;
    s->swizzle = d.swizzle;
    s->isDepth = d.isDepth;
    s->fmt = d.isDepth && !forRendering ? comparison_format_info(d.format) : format_info(d.format, d.isDepth);
    s->renderTarget = forRendering;
    s->scale = forRendering ? wanted_scale(s.get()) : 1.0f;
    create_surface_image(s.get());  // (throws for an unsupported format: the GX2 command is skipped and logged)
    s->scalable = screen_shaped(s.get());
    s->addrWrites = &S.addrWrites[key];
    s->useFrame = R.frame + 1;
    auto* raw = s.get();
    S.byAddr.emplace(key, std::move(s));
    S.list.push_back(raw);
    R.surfaceEpoch++;
    return raw;
}

namespace {
// the last render-target lookup of each slot, reused while its registers and the surface set are unchanged
struct TargetCache {
    uint64_t epoch = 0;
    uint32_t regs[6] = {};
    Surface* s = nullptr;
    uint32_t slice = 0;
    bool hit(const uint32_t* r, uint32_t* outSlice) const {
        if (epoch != R.surfaceEpoch || memcmp(regs, r, sizeof regs)) return false;
        if (outSlice) *outSlice = slice;
        return true;
    }
    Surface* fill(const uint32_t* r, Surface* surface, const uint32_t* outSlice) {
        epoch = R.surfaceEpoch;  // after the lookup, which may have created the surface
        memcpy(regs, r, sizeof regs);
        s = surface;
        slice = outSlice ? *outSlice : 0;
        return surface;
    }
};
TargetCache colorCache[8], depthCache;

// the surface the color registers of slot i describe (format: theirs), created when new
Surface* color_target_lookup(const uint32_t* regs, int i, uint32_t* slice, uint32_t format, const uint32_t* key) {
    uint32_t base = regs[mmCB_COLOR0_BASE + i];
    uint32_t size = regs[mmCB_COLOR0_SIZE + i], info = regs[mmCB_COLOR0_INFO + i];
    uint32_t pitch = ((size & 0x3FF) + 1) * 8;
    uint32_t height = (((size >> 10) & 0xFFFFF) + 1) * 64 / pitch;
    // our convention (GX2SetColorBuffer, gx2.h kColorTarget3D): TILE = width | slices << 16 | volume flag, FRAG =
    // height. deko3d draws a volume's slices as layers either way (volume_source samples their 3D copy)
    uint32_t w = regs[mmCB_COLOR0_TILE + i] & 0xFFFF, h = regs[mmCB_COLOR0_FRAG + i];
    uint32_t slices = gx2::color_target_slices(regs[mmCB_COLOR0_TILE + i]);
    if (slice) *slice = slices > 1 ? std::min<uint32_t>(regs[mmCB_COLOR0_VIEW + i] & 0x7FF, slices - 1) : 0;
    SurfaceDesc d;
    d.addr = base;
    d.width = w ? w : pitch;
    d.height = h ? h : height;
    d.pitch = pitch;
    d.format = format;
    d.tileMode = (info >> 8) & 0xF;
#ifdef NEXO_GENERIC
    gx2::target_views::decode_color(d, base);
#endif
    d.slices = slices;
    d.dim = slices > 1 ? kDim2DArray : kDim2D;
    return colorCache[i].fill(key, find_or_create_surface(d, true), slice);
}
}  // namespace

Surface* color_target(const uint32_t* regs, int i, uint32_t* slice, bool* srgbView) {
    if (srgbView) *srgbView = false;
    const uint32_t base = regs[mmCB_COLOR0_BASE + i];
    if (!base) return nullptr;
    static const uint32_t numberBits[8] = {0, 0x200, 0, 0, 0x100, 0x300, 0x400, 0x800};
    const uint32_t info = regs[mmCB_COLOR0_INFO + i], format = ((info >> 2) & 0x3F) | numberBits[(info >> 12) & 7];
    const uint32_t key[6] = {base, regs[mmCB_COLOR0_SIZE + i], info, regs[mmCB_COLOR0_TILE + i], regs[mmCB_COLOR0_FRAG + i],
                             regs[mmCB_COLOR0_VIEW + i]};
    Surface* s = colorCache[i].hit(key, slice) ? colorCache[i].s : color_target_lookup(regs, i, slice, format, key);
    if (srgbView && s) *srgbView = srgb_twins(s->format, format);
    return s;
}

Surface* depth_target(const uint32_t* regs, uint32_t* slice) {
    uint32_t base = regs[mmDB_DEPTH_BASE];
    if (!base) return nullptr;
    const uint32_t key[6] = {base, regs[gx2::kDepthSlicesReg], regs[mmDB_DEPTH_VIEW], regs[mmDB_DEPTH_SIZE],
                             regs[mmDB_DEPTH_INFO], regs[mmDB_HTILE_DATA_BASE]};
    if (depthCache.hit(key, slice)) return depthCache.s;
    uint32_t slices = std::max<uint32_t>(regs[gx2::kDepthSlicesReg], 1);
    if (slice) *slice = slices > 1 ? std::min<uint32_t>(regs[mmDB_DEPTH_VIEW] & 0x7FF, slices - 1) : 0;
    uint32_t size = regs[mmDB_DEPTH_SIZE], info = regs[mmDB_DEPTH_INFO];
    uint32_t pitch = ((size & 0x3FF) + 1) * 8;
    uint32_t height = (((size >> 10) & 0xFFFFF) + 1) * 64 / pitch;
    uint32_t wh = regs[mmDB_HTILE_DATA_BASE];  // our convention: width << 16 | height
    static const uint32_t fmts[8] = {0, 0x005, 0, 0x011, 0, 0x811, 0x80E, 0x81C};
    SurfaceDesc d;
    d.addr = base;
    d.width = wh ? (wh >> 16) : pitch;
    d.height = wh ? (wh & 0xFFFF) : height;
    d.pitch = pitch;
    d.format = fmts[info & 7];
#ifdef NEXO_GENERIC
    d.tileMode = (info >> 15) & 0xF;
#endif
    d.isDepth = true;
    d.slices = slices;
    d.dim = slices > 1 ? kDim2DArray : kDim2D;
    return depthCache.fill(key, find_or_create_surface(d, true), slice);
}

Surface* surface_from_color_buffer(uint32_t addr, uint32_t* firstSlice, uint32_t* numSlices) {
    auto* cb = (GX2::GX2ColorBuffer*)mem::ptr(addr);
    SurfaceDesc d;
    uint32_t slices = gx2::color_buffer_slices(cb);  // (a 3D buffer's slices as layers)
    d.slices = slices;
    d.dim = slices > 1 ? kDim2DArray : kDim2D;
    if (firstSlice) *firstSlice = std::min<uint32_t>(cb->viewFirstSlice, slices - 1);
    if (numSlices)
        *numSlices = std::clamp<uint32_t>(cb->viewNumSlices, 1, slices - std::min<uint32_t>(cb->viewFirstSlice, slices - 1));
#ifdef NEXO_GENERIC
    d.tileMode = cb->viewMip ? (cb->reg_info >> 8) & 0xf : uint32_t(cb->surface.tileMode.value());
    gx2::target_views::decode_color(d, gx2::color_buffer_address(cb));
    d.width = gx2::target_views::extent(cb->surface.width, cb->viewMip);
    d.height = gx2::target_views::extent(cb->surface.height, cb->viewMip);
    d.pitch = cb->viewMip ? ((cb->reg_size & 0x3ff) + 1) * 8 : uint32_t(cb->surface.pitch);
#else
    d.addr = gx2::color_buffer_address(cb);
    d.width = std::max<uint32_t>(cb->surface.width >> cb->viewMip, 1);
    d.height = std::max<uint32_t>(cb->surface.height >> cb->viewMip, 1);
    d.pitch = cb->surface.pitch;
    d.tileMode = (uint32_t)cb->surface.tileMode.value();
#endif
    d.format = (uint32_t)cb->surface.format.value();
    return find_or_create_surface(d, true);
}

Surface* surface_from_depth_buffer(uint32_t addr, uint32_t* firstSlice, uint32_t* numSlices) {
    auto* db = (GX2::GX2DepthBuffer*)mem::ptr(addr);
    SurfaceDesc d;
#ifdef NEXO_GENERIC
    uint32_t slices = gx2::target_views::layers(db->surface, db->viewMip);
#else
    uint32_t slices = db->surface.dim.value() == Latte::E_DIM::DIM_2D_ARRAY ? std::max<uint32_t>(db->surface.depth, 1) : 1;
#endif
    d.slices = slices;
    d.dim = slices > 1 ? kDim2DArray : kDim2D;
    if (firstSlice) *firstSlice = std::min<uint32_t>(db->viewFirstSlice, slices - 1);
    if (numSlices)
        *numSlices = std::clamp<uint32_t>(db->viewNumSlices, 1, slices - std::min<uint32_t>(db->viewFirstSlice, slices - 1));
#ifdef NEXO_GENERIC
    d.addr = gx2::target_views::storage(db->surface, db->viewMip);
    d.width = gx2::target_views::extent(db->surface.width, db->viewMip);
    d.height = gx2::target_views::extent(db->surface.height, db->viewMip);
    d.pitch = db->viewMip ? ((db->reg_size & 0x3ff) + 1) * 8 : uint32_t(db->surface.pitch);
#else
    d.addr = db->surface.imagePtr;
    d.width = db->surface.width;
    d.height = db->surface.height;
    d.pitch = db->surface.pitch;
#endif
    d.format = (uint32_t)db->surface.format.value();
    d.tileMode = (uint32_t)db->surface.tileMode.value();
    d.isDepth = true;
    return find_or_create_surface(d, true);
}

namespace {
// the surface the texture words describe (addr 0: none)
SurfaceDesc texture_desc(const uint32_t* w, bool isDepthSampler) {
    Latte::LATTE_SQ_TEX_RESOURCE_WORD0_N w0;
    Latte::LATTE_SQ_TEX_RESOURCE_WORD1_N w1;
    Latte::LATTE_SQ_TEX_RESOURCE_WORD4_N w4;
    Latte::LATTE_SQ_TEX_RESOURCE_WORD5_N w5;
    memcpy(static_cast<void*>(&w0), &w[0], 4);
    memcpy(static_cast<void*>(&w1), &w[1], 4);
    memcpy(static_cast<void*>(&w4), &w[4], 4);
    memcpy(static_cast<void*>(&w5), &w[5], 4);
    SurfaceDesc d;
    uint32_t addr = w[2] << 8, mipAddr = w[3] << 8;
#ifdef NEXO_GENERIC
    if (!addr && (!mipAddr || !w5.get_LAST_LEVEL())) return d;
#else
    if (!addr) return d;
#endif
    auto dim = w0.get_DIM();
    uint32_t pitch = (w0.get_PITCH() + 1) << 3;
    uint32_t width = w0.get_WIDTH() + 1;
    uint32_t height = w1.get_HEIGHT() + 1;
    uint32_t depth = w1.get_DEPTH();
    if (dim == Latte::E_DIM::DIM_2D_ARRAY || dim == Latte::E_DIM::DIM_3D || dim == Latte::E_DIM::DIM_2D_ARRAY_MSAA ||
        dim == Latte::E_DIM::DIM_1D_ARRAY)
        depth += 1;
    else {
        if (dim == Latte::E_DIM::DIM_CUBEMAP) depth = 6 * (depth + 1);
        if (depth == 0) depth = 1;
    }
    if (dim == Latte::E_DIM::DIM_1D || dim == Latte::E_DIM::DIM_1D_ARRAY) height = 1;
    auto tileMode = w0.get_TILE_MODE();
    if (Latte::IsCompressedFormat(w1.get_DATA_FORMAT())) pitch /= 4;
    uint32_t swizzle = 0;
    if (Latte::TM_IsMacroTiled(tileMode)) {
        swizzle = addr & 0x700;
        addr &= ~0x700u;
    }
    d.addr = addr;
    d.mipAddr = mipAddr;
    d.width = width;
    d.height = height;
    d.slices = depth;
    d.pitch = pitch;
    d.mips = w5.get_LAST_LEVEL() + 1;
#ifdef NEXO_GENERIC
    if (gfx::texture_views::multisampled(dim)) d.mips = 1;
#endif
    d.format = (uint32_t)LatteTexture_ReconstructGX2Format(w1, w4);
    d.dim = (uint32_t)dim;
    d.tileMode = (uint32_t)tileMode;
    d.swizzle = swizzle;
    d.isDepth = isDepthSampler;
    return d;
}
}  // namespace

Surface* sampled_texture(const uint32_t* w, bool isDepthSampler, bool* unique) {
    if (unique) *unique = false;
    const SurfaceDesc d = texture_desc(w, isDepthSampler);
    if (!d.addr) {
#ifdef NEXO_GENERIC
        if (d.mipAddr >= 0x10000 && d.mips > 1 && (d.width > 1 || d.height > 1)) {
            auto* partial = find_or_create_surface(d, false);
            if (!partial || partial->mips < 2) return nullptr;
            const auto& g = layout(partial);
            for (uint32_t i = 1; i < partial->mips; ++i) {
                const uint64_t bytes = g.info[i].surfSize;
                if (!bytes || bytes > UINT32_MAX || !cafe_sync::mapped(g.levels[i].address, uint32_t(bytes)))
                    return nullptr;
            }
            if (unique) *unique = S.byAddr.count(d.mipAddr) == 1;
            upload_surface(partial);
            return partial;
        }
#endif
        return nullptr;
    }
    // a comparison sampler whose descriptor spells a color format (RGBA8) at memory the GPU wrote as depth: that
    // depth image, before a converted color texture (comparison_format_info; as gfx/vulkan)
    if (isDepthSampler && format_lookup(d.format, true).image == DkImageFormat_None) {
        Surface* rendered = nullptr;
        auto range = S.byAddr.equal_range(d.addr);
        for (auto it = range.first; it != range.second; ++it) {
            Surface* c = it->second.get();
            if (!c->isDepth || !c->gpuWritten || !c->fmt.depth || c->fmt.convert == Convert::RGBA8_DEPTH ||
                c->width != d.width || c->height != d.height || c->slices != d.slices)
                continue;
            if (!rendered || c->writeSeq > rendered->writeSeq) rendered = c;
        }
        if (rendered) {
            if (unique) *unique = S.byAddr.count(d.addr) == 1;
            return found(rendered);
        }
    }
    Surface* s = find_or_create_surface(d, false);
    if (unique) *unique = S.byAddr.count(d.addr) == 1;
    upload_surface(s);
    return s;
}

// ---------------------------------------------------------------- copies
namespace {
bool same_2d_class(const Surface* a, const Surface* b) {
    return format_can_2d(a->fmt.image) && format_can_2d(b->fmt.image) && a->img.type != DkImageType_3D &&
           b->img.type != DkImageType_3D && a->fmt.depth == b->fmt.depth &&
           (!a->fmt.depth || a->fmt.image == b->fmt.image);
}
}  // namespace

void blit(Surface* src, uint32_t srcLevel, uint32_t srcLayer, uint32_t sw, uint32_t sh, Surface* dst, uint32_t dstLevel,
          uint32_t dstLayer, uint32_t dw, uint32_t dh) {
    if (!src || !dst || !src->img.valid || !dst->img.valid) return;
    // guest sizes -> image pixels (scaled surfaces have one level)
    sw = scaled_size(sw, src->scale);
    sh = scaled_size(sh, src->scale);
    dw = scaled_size(dw, dst->scale);
    dh = scaled_size(dh, dst->scale);
    sw = std::min(sw, std::max(src->img.pw >> srcLevel, 1u));
    sh = std::min(sh, std::max(src->img.ph >> srcLevel, 1u));
    dw = std::min(dw, std::max(dst->img.pw >> dstLevel, 1u));
    dh = std::min(dh, std::max(dst->img.ph >> dstLevel, 1u));
    if (!sw || !sh || !dw || !dh) return;
    transfer_begin();
    if (same_2d_class(src, dst) && !src->fmt.compressed) {
        // 2D engine (depth always: plan section 3)
        DkImageView sv = transfer_view(src->img, srcLevel), dv = transfer_view(dst->img, dstLevel);
        const DkImageRect sr = {0, 0, src->img.type == DkImageType_2D ? 0 : srcLayer, sw, sh, 1};
        const DkImageRect dr = {0, 0, dst->img.type == DkImageType_2D ? 0 : dstLayer, dw, dh, 1};
        const bool linear = (sw != dw || sh != dh) && !src->fmt.depth && src->fmt.kind == FormatInfo::FLOAT;
        dkCmdBufBlitImage(R.cmd, &sv, &sr, &dv, &dr, linear ? DkBlitFlag_FilterLinear : DkBlitFlag_FilterNearest, 0);
        depth_changed(dst);
    } else if (sw == dw && sh == dh && src->fmt.hostBytesPerBlock == dst->fmt.hostBytesPerBlock &&
               src->fmt.compressed == dst->fmt.compressed && src->fmt.depth == dst->fmt.depth) {
        copy_image(src, srcLevel, srcLayer, dst, dstLevel, dstLayer, sw, sh, 1);
    } else {
        static int logged = 0;
        if (logged++ < 20)
            LOG("[dk] blit %s (%ux%u) -> %s (%ux%u) skipped: formats 0x%X -> 0x%X have no 2D-engine path", describe(src).c_str(),
                sw, sh, describe(dst).c_str(), dw, dh, src->format, dst->format);
    }
    transfer_end();
}

Surface* feedback_copy(Surface* s) {
    static std::unordered_map<Surface*, std::pair<uint64_t, std::unique_ptr<Surface>>> copies;
    if (!s || !s->img.valid) return s;
    auto& [seq, copy] = copies[s];
    if (copy && (copy->scale != s->scale || copy->img.pw != s->img.pw || copy->img.ph != s->img.ph ||
                 copy->mips != s->mips)) {
        destroy_surface_image(copy.get());
        copy.reset();
    }
    if (!copy) {
        copy = std::make_unique<Surface>();
        copy->width = s->width;
        copy->height = s->height;
        copy->slices = s->slices;
        copy->dim = s->dim;
        copy->format = s->format;
        copy->isDepth = s->isDepth;
        copy->fmt = s->fmt;
        copy->mips = s->mips;
        copy->gpuWritten = true;
        copy->scale = s->scale;
        create_surface_image_or_reset(copy);
        seq = ~0ull;  // A new image may have writeSeq zero.
    }
    if (seq != s->writeSeq) {
        R.perf.feedbackCopies++;
        if (g_traceFrame) trace_event("feedback copy of %s", trace_name(s).c_str());
        const uint32_t layers = s->img.type == DkImageType_3D ? 1 : s->img.layers;
        if (!s->fmt.depth) transfer_begin();
        for (uint32_t level = 0; level < s->mips; ++level) {
            if (s->fmt.depth) {
                const uint32_t w = std::max(s->width >> level, 1u), h = std::max(s->height >> level, 1u);
                for (uint32_t layer = 0; layer < layers; ++layer)
                    blit(s, level, layer, w, h, copy.get(), level, layer, w, h);
            } else {
                copy_image(s, level, 0, copy.get(), level, 0, std::max(s->img.pw >> level, 1u),
                           std::max(s->img.ph >> level, 1u),
                           s->img.type == DkImageType_3D ? std::max(s->slices >> level, 1u) : layers);
            }
        }
        if (!s->fmt.depth) transfer_end();
        // A chain or 3D view built from the snapshot also caches by writeSeq.
        // Retaining sequence zero kept the first pass forever, even after a copy.
        note_write(copy.get());
        seq = s->writeSeq;
    }
    return copy.get();
}

Surface* volume_source(Surface* s, const uint32_t* texWords) {
    Latte::LATTE_SQ_TEX_RESOURCE_WORD0_N w0;
    memcpy(static_cast<void*>(&w0), texWords, 4);
    if (w0.get_DIM() != Latte::E_DIM::DIM_3D || !s || !s->img.valid || !s->gpuWritten || s->img.type != DkImageType_2DArray)
        return s;
    static std::unordered_map<Surface*, std::pair<uint64_t, std::unique_ptr<Surface>>> copies;
    auto& [seq, copy] = copies[s];
    if (copy && (copy->img.pw != s->img.pw || copy->img.ph != s->img.ph || copy->slices != s->img.layers ||
                 copy->fmt.image != s->fmt.image)) {
        destroy_surface_image(copy.get());
        copy.reset();
    }
    if (!copy) {
        copy = std::make_unique<Surface>();
        copy->width = s->img.pw;
        copy->height = s->img.ph;
        copy->slices = s->img.layers;
        copy->dim = uint32_t(Latte::E_DIM::DIM_3D);
        copy->format = s->format;
        copy->isDepth = s->isDepth;
        copy->fmt = s->fmt;
        copy->mips = 1;
        copy->gpuWritten = true;
        create_surface_image_or_reset(copy);
        seq = 0;
        LOG("[dk] %s is sampled as a 3D texture: its %u layers are copied into one (%s)", describe(s).c_str(),
            s->img.layers, describe(copy.get()).c_str());
    }
    if (seq != s->writeSeq) {
        if (g_traceFrame) trace_event("3D copy of %s", trace_name(s).c_str());
        // (the copy engine: layer z of the array -> slice z of the 3D image)
        transfer_begin();
        copy_image(s, 0, 0, copy.get(), 0, 0, s->img.pw, s->img.ph, s->img.layers);
        transfer_end();
        note_write(copy.get());
        seq = s->writeSeq;
    }
    return copy.get();
}

namespace {
bool env_on(const char* name) {
    const char* e = getenv(name);
    return !e || atoi(e) != 0;
}
// the Switch tab's two options (on by default; WWHD_BLOOM=0 / WWHD_DISTANCE_BLUR=0 off at start); the other chains
// (the light buffer's, the depth reduction's: shadows and ambient occlusion as on the Wii U) are always made, unless
// WWHD_NO_RT_MIPS=1 turns every chain off
std::atomic<bool> g_bloom{env_on("WWHD_BLOOM")}, g_blur{env_on("WWHD_DISTANCE_BLUR")};
const bool g_noChains = getenv("WWHD_NO_RT_MIPS") != nullptr;
}
bool bloom_enabled() { return g_bloom.load(std::memory_order_relaxed); }
void set_bloom(bool on) {
    if (g_bloom.exchange(on) != on) LOG("[dk] bloom (its mip chain, issue #15) %s", on ? "on" : "off");
}
bool blur_enabled() { return g_blur.load(std::memory_order_relaxed); }
void set_blur(bool on) {
    if (g_blur.exchange(on) != on) LOG("[dk] distance blur (its mip chain, issue #15) %s", on ? "on" : "off");
}

Surface* mip_chain(Surface* s, const uint32_t* texWords, const uint32_t* samplerWords, Surface* const* targets,
                   size_t numTargets) {
    if (g_noChains || !s || !s->img.valid || !s->gpuWritten || s->mips != 1 || s->slices != 1 || s->fmt.depth ||
        s->fmt.compressed || s->fmt.kind != FormatInfo::FLOAT || s->img.type != DkImageType_2D || !format_can_2d(s->fmt.image))
        return s;
    const SurfaceDesc d = texture_desc(texWords, false);
    uint32_t full = 1;
    while ((std::max(s->width, s->height) >> full) > 0) full++;
    const uint32_t mips = std::min({d.mips, full, 16u});
    if (mips <= 1) return s;
    // which option the chain belongs to: the bloom's is the only one with more than two levels (320x180, four);
    // the half-size picture (640x360 RGB10A2, two levels) gives the distance blur (far places out of focus)
    if (mips > 2 ? !bloom_enabled() : s->format == 0x019 && !blur_enabled()) return s;
    // the game's own levels
    Surface* levels[16] = {};
    for (uint32_t l = 1; l < mips; l++) {
        levels[l] = gfx::render_mips::game_level(d, l, S.byAddr);
        if (levels[l] && (!levels[l]->img.valid || !same_2d_class(levels[l], s))) levels[l] = nullptr;
    }
    // per level, what it was last copied from (the surface and its writeSeq; a halved level: none)
    struct Chain {
        std::unique_ptr<Surface> c;
        const Surface* from[16] = {};
        uint64_t seq[16] = {};
    };
    static std::unordered_map<Surface*, Chain> chains;
    Chain& ch = chains[s];
    auto& c = ch.c;
    if (c && (c->mips != mips || c->width != s->width || c->height != s->height || c->fmt.image != s->fmt.image)) {
        destroy_surface_image(c.get());
        c.reset();
    }
    if (!c) {
        c = std::make_unique<Surface>();
        c->width = s->width;
        c->height = s->height;
        c->dim = s->dim;
        c->format = s->format;
        c->fmt = s->fmt;
        c->mips = mips;  // (the image at the guest size: create_surface_image keeps a mip chain at scale 1)
        c->gpuWritten = true;
        create_surface_image_or_reset(c);
        for (uint32_t l = 0; l < 16; l++) ch.seq[l] = ~0ull;
    }
    // The levels this lookup can read: the sampler's LOD clamp (as make_sampler gives it to deko3d). The game
    // renders its chain a level at a time and samples it after each pass with the LOD clamped to one level, so
    // bringing every level up to date at every lookup would copy the whole chain several times a frame.
    Latte::LATTE_SQ_TEX_SAMPLER_WORD0_0 sw0;
    Latte::LATTE_SQ_TEX_SAMPLER_WORD1_0 sw1;
    memcpy(static_cast<void*>(&sw0), samplerWords, 4);
    memcpy(static_cast<void*>(&sw1), samplerWords + 1, 4);
    const float minLod = sw1.get_MIN_LOD() / 64.f, maxLod = uint32_t(sw0.get_MIP_FILTER()) ? sw1.get_MAX_LOD() / 64.f : 0.f;
#ifdef NEXO_GENERIC
    const auto range = gfx::texture_views::select(texWords, mips, 1);
    const uint32_t first = range.first, last = range.last;
#else
    const uint32_t first = 0, last = mips - 1;
#endif
    uint32_t lo = std::min(first + uint32_t(std::min(minLod, maxLod)), last);
    const uint32_t hi = std::min(first + uint32_t(std::ceil(std::max(minLod, maxLod))), last);
    while (lo > 0 && !levels[lo]) lo--;  // a halved level needs the ones below it
    // the draw renders into a level it can read: the one-level surface, as before the chains
    for (uint32_t l = lo; l <= hi; l++)
        for (size_t t = 0; levels[l] && t < numTargets; t++)
            if (targets[t] == levels[l]) {
                static int logged = 0;
                if (logged++ < 4)
                    LOG("[dk] mip chain of %s not used: the draw renders into its level %u (%s)", describe(s).c_str(), l,
                        describe(levels[l]).c_str());
                return s;
            }
    // Level 0 from the surface (its internal resolution down to the guest size), each further level the game's
    // own when it rendered one, else the previous level halved (again when that one was copied); only levels whose
    // source changed are copied
    static uint64_t g_lookups = 0, g_levelCopies = 0, g_logFrame = 0;
    g_lookups++;
    bool copied = false, below = false;  // below: the previous level was copied now
    for (uint32_t l = lo; l <= hi; l++) {
        const Surface* src = l == 0 ? s : levels[l];
        const uint64_t seq = src ? src->writeSeq : 0;
        if (src ? ch.from[l] == src && ch.seq[l] == seq : !below && ch.from[l] == nullptr && ch.seq[l] != ~0ull) {
            below = false;
            continue;
        }
        if (!copied && g_traceFrame) trace_event("mip chain of %s (%u levels) from level %u", trace_name(s).c_str(), mips, l);
        const uint32_t w = std::max(c->width >> l, 1u), h = std::max(c->height >> l, 1u);
        if (src)
            blit(const_cast<Surface*>(src), 0, 0, src->width, src->height, c.get(), l, 0, w, h);
        else
            blit(c.get(), l - 1, 0, std::max(c->width >> (l - 1), 1u), std::max(c->height >> (l - 1), 1u), c.get(), l, 0, w, h);
        ch.from[l] = src;
        ch.seq[l] = seq;
        below = copied = true;
        g_levelCopies++;
    }
    if (copied) note_write(c.get());
    if (R.frame >= g_logFrame + 600) {
        if (g_logFrame)
            LOG("[dk] mip chains: %.1f lookups, %.2f level copies per frame", double(g_lookups) / double(R.frame - g_logFrame),
                double(g_levelCopies) / double(R.frame - g_logFrame));
        g_logFrame = R.frame;
        g_lookups = g_levelCopies = 0;
    }
    static int logged = 0;
    if (copied && logged++ < 8) {
        uint32_t fromGame = 0;
        for (uint32_t l = 1; l < mips; l++) fromGame += levels[l] != nullptr;
        LOG("[dk] mip chain for %s: %u levels, %u of them the game's own", describe(s).c_str(), mips, fromGame);
    }
    return c.get();
}

// ---------------------------------------------------------------- CPU reads (dk_surfaces.h cpu_read_surface)
namespace {
std::vector<Surface*> g_writebacks;
// the copy engine's destination (CPU-cached, grown as needed) and the commands that fill it
struct WritebackMemory {
    static constexpr uint32_t kCmdSize = 64u << 10;
    DkMemBlock mem = nullptr, cmdMem = nullptr;
    DkCmdBuf cmd = nullptr;
    uint32_t size = 0;
    bool fit(uint32_t bytes) {
        if (!cmd) {
            DkMemBlockMaker m;
            dkMemBlockMakerDefaults(&m, R.device, kCmdSize);
            m.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuUncached;
            cmdMem = dkMemBlockCreate(&m);
            DkCmdBufMaker cm;
            dkCmdBufMakerDefaults(&cm, R.device);
            cmd = dkCmdBufCreate(&cm);
        }
        if (bytes <= size) return true;
        if (mem) dkMemBlockDestroy(mem);  // (idle: every use waits for the queue)
        size = (bytes + (1u << 20) - 1) & ~((1u << 20) - 1);
        LOG("[dk] creating memory block: CPU-read surfaces' writeback (%u MiB, CPU-cached)", size >> 20);
        log_flush();  // deko3d aborts when a creation fails
        DkMemBlockMaker m;
        dkMemBlockMakerDefaults(&m, R.device, size);
        m.flags = DkMemBlockFlags_CpuCached | DkMemBlockFlags_GpuUncached;
        mem = dkMemBlockCreate(&m);
        dkMemBlockFlushCpuCache(mem, 0, size);  // no CPU line of it left to be written back over the GPU's data
        return true;
    }
} g_wbMem;
// the guest-size images that scaled surfaces are resampled into before they are read
std::unordered_map<Surface*, std::unique_ptr<Surface>> g_wbSized;
}  // namespace

void queue_guest_writeback(Surface* s) {
    s->writebackPending = true;
    g_writebacks.push_back(s);
}

void guest_writeback() {
    if (g_writebacks.empty()) return;
    std::vector<Surface*> list;
    list.swap(g_writebacks);
    begin_commands();
    struct Item {
        Surface *s, *src;
        uint32_t offset;
    };
    std::vector<Item> items;
    uint32_t total = 0;
    for (Surface* s : list) {
        s->writebackPending = false;
        if (!s->img.valid || s->fmt.compressed || s->fmt.convert != Convert::NONE || s->img.type != DkImageType_2D) {
            static int logged = 0;
            if (logged++ < 10)
                LOG("[dk] %s is not written back to guest memory for the CPU (its format or shape)", describe(s).c_str());
            continue;
        }
        Surface* src = s;
        if (s->img.pw != s->width || s->img.ph != s->height) {  // at an internal resolution: the guest size first
            auto& sized = g_wbSized[s];
            if (sized && sized->fmt.image != s->fmt.image) {
                destroy_surface_image(sized.get());
                sized.reset();
            }
            if (!sized) {
                sized = std::make_unique<Surface>();
                sized->width = s->width;
                sized->height = s->height;
                sized->format = s->format;
                sized->fmt = s->fmt;
                sized->gpuWritten = true;
                create_surface_image_or_reset(sized);
            }
            blit(s, 0, 0, s->width, s->height, sized.get(), 0, 0, s->width, s->height);
            src = sized.get();
        }
        items.push_back({s, src, total});
        total += (s->width * s->height * s->fmt.bytesPerBlock + 255) & ~255u;
    }
    if (items.empty()) return;
    R.perf.writebacks += items.size();
    const uint64_t t0 = now_ns();
    submit_commands("CPU-read surfaces");  // what wrote them (and the resampling)
    if (dkQueueIsInErrorState(R.queue) || !g_wbMem.fit(total)) return;
    DkCmdBuf cmd = g_wbMem.cmd;
    dkCmdBufClear(cmd);
    dkCmdBufAddMemory(cmd, g_wbMem.cmdMem, 0, WritebackMemory::kCmdSize);
    dkCmdBufBarrier(cmd, DkBarrier_Full, DkInvalidateFlags_Image);
    for (const Item& it : items) {
        DkImageView v;
        dkImageViewDefaults(&v, &it.src->img.image);
        const DkImageRect rect = {0, 0, 0, it.s->width, it.s->height, 1};
        const DkCopyBuf dst = {dkMemBlockGetGpuAddr(g_wbMem.mem) + it.offset, 0, 0};
        dkCmdBufCopyImageToBuffer(cmd, &v, &rect, &dst, 0);
    }
    // the copies' writes out of the GPU's L2 into memory before the CPU reads them
    dkCmdBufBarrier(cmd, DkBarrier_Full, DkInvalidateFlags_L2Cache);
    {
        Stage stage("deko3d: CPU-read surfaces' writeback");
        stream_copies_finish();  // (issue #145) the copy thread's bytes before the GPU can read them
        dkQueueSubmitCommands(R.queue, dkCmdBufFinishList(cmd));
        dkQueueWaitIdle(R.queue);
    }
    if (dkQueueIsInErrorState(R.queue)) {
        LOG("[dk] the deko3d queue went into an error state during the CPU-read surfaces' writeback");
        return;
    }
    dkMemBlockFlushCpuCache(g_wbMem.mem, 0, total);  // the CPU's view of the block: what the GPU wrote
    const uint8_t* cpu = static_cast<const uint8_t*>(dkMemBlockGetCpuAddr(g_wbMem.mem));
    for (const Item& it : items) {
        // linear guest layout: row y at y * pitch texels
        const Surface* s = it.s;
        const uint32_t bpb = s->fmt.bytesPerBlock, pitch = std::max(s->pitch, s->width);
        const size_t rowBytes = size_t(s->width) * bpb;
        for (uint32_t y = 0; y < s->height; y++)
            memcpy(mem::ptr(s->addr + uint32_t(size_t(y) * pitch * bpb)), cpu + it.offset + y * rowBytes, rowBytes);
        static int logged = 0;
        if (logged++ < 20)
            LOG("[dk] %s written back to guest memory for the CPU (%.2f ms with the GPU wait)%s", describe(s).c_str(),
                double(now_ns() - t0) / 1e6, logged == 20 ? " (no more of these lines)" : "");
    }
}

// ---------------------------------------------------------------- clears
namespace {
void bind_whole(uint32_t pw, uint32_t ph) {
    const DkViewport vp = {0.0f, 0.0f, float(pw), float(ph), 0.0f, 1.0f};
    const DkScissor sc = {0, 0, pw, ph};
    dkCmdBufSetViewports(R.cmd, 0, &vp, 1);
    dkCmdBufSetScissors(R.cmd, 0, &sc, 1);
}
// what a clear wrote is visible to the commands after it (sampling, copies): its barrier, or with hazard
// tracking the next draw's that samples it (dk_sync.h)
void clear_done(Surface* s, bool depthCleared = false, uint32_t lastSlice = 0) {
    sync_clear_end(s, depthCleared, lastSlice);
    g_clearWork++;
    forget_state();
}
}  // namespace

void clear_color(const uint32_t*, uint32_t cb, const float rgba[4]) {
    ScopedTime timer{R.perf.clearNs};
    R.perf.clears++;
    R.counts.clears++;
    uint32_t first, num;
    auto* s = surface_from_color_buffer(cb, &first, &num);
    if (!s || s->fmt.depth || s->fmt.compressed || !s->img.valid) return;
    if (!format_can_render(s->fmt.image)) {
        static int logged = 0;
        if (logged++ < 10) LOG("[dk] color clear of %s skipped: its format cannot render", describe(s).c_str());
        return;
    }
    if (skip_gamepad() && gamepad_only(s)) {
        R.perf.gamepadClearsSkipped++;
        return;
    }
    if (skip_tv() && tv_only(s)) {
        R.perf.tvClearsSkipped++;
        return;
    }
    before_write(s);
    s->hudFull = false;
    s->derivedFrom = nullptr;
    fit_scale(s, false);  // cleared whole: nothing to keep
    gpu_pass_mark("clear", s, nullptr);
    if (g_traceFrame) trace_event("clear %s", trace_name(s).c_str());
    sync_clear_begin(s);
    bind_whole(s->img.pw, s->img.ph);
    const bool srgbView = srgb_twins(s->format, uint32_t(reinterpret_cast<GX2::GX2ColorBuffer*>(mem::ptr(cb))->surface.format.value()));
    for (uint32_t slice = first; slice < first + num; slice++) {
        DkImageView v;
        target_view(s, 0, slice, &v, srgbView);  // (a linear clear value: an sRGB view encodes it)
        const DkImageView* colors[] = {&v};
        dkCmdBufBindRenderTargets(R.cmd, colors, 1, nullptr);
        // like a Vulkan clear: the value is linear, sRGB targets encode it
        if (s->fmt.kind == FormatInfo::UINT) {
            uint32_t u[4];
            for (int i = 0; i < 4; i++) u[i] = std::isnan(rgba[i]) ? 0 : (uint32_t)std::clamp(double(rgba[i]), 0.0, 4294967295.0);
            dkCmdBufClearColorUint(R.cmd, 0, DkColorMask_RGBA, u[0], u[1], u[2], u[3]);
        } else if (s->fmt.kind == FormatInfo::SINT) {
            int32_t v4[4];
            for (int i = 0; i < 4; i++)
                v4[i] = std::isnan(rgba[i]) ? 0 : (int32_t)std::clamp(double(rgba[i]), -2147483648.0, 2147483647.0);
            dkCmdBufClearColorSint(R.cmd, 0, DkColorMask_RGBA, v4[0], v4[1], v4[2], v4[3]);
        } else
            dkCmdBufClearColorFloat(R.cmd, 0, DkColorMask_RGBA, rgba[0], rgba[1], rgba[2], rgba[3]);
    }
    clear_done(s);
    mark_gpu_written(s);
}

void clear_depth_stencil(const uint32_t*, uint32_t db, float depth, uint32_t stencil, uint32_t flags) {
    ScopedTime timer{R.perf.clearNs};
    R.perf.clears++;
    R.counts.clears++;
    uint32_t first, num;
    auto* s = surface_from_depth_buffer(db, &first, &num);
    if (!s || !s->img.valid || !s->fmt.depth) return;
    bool d = flags & 1, st = (flags & 2) && s->fmt.stencil;
    if (!d && !st) return;
    before_write(s);
    if (coffee_image::shadows.enabled && d && !s->fmt.stencil && first == 0 && num == 1 &&
        s->img.type == DkImageType_2D && s->img.layers == 1 && s->scale == 1.f &&
        format_can_2d(s->fmt.image) && coffee_image::shadows.on_full_clear(s, g_shadowFrame)) {
        try {
            rescale_surface(s, g_shadowFrame, false, true);
            LOG("[dk] comparison depth map %08X: %u -> %u", s->addr, s->width, s->img.pw);
        } catch (const std::exception& e) {
            // rescale_surface restores the original if image creation failed.
            if (s->scale != 1.f || !s->img.valid) throw;
            coffee_image::shadows.failed(s);
            LOG("[dk] comparison depth map %08X kept at native size: %s", s->addr, e.what());
        }
    }
    fit_scale(s, !(d && (st || !s->fmt.stencil)));  // what the clear leaves is kept
    gpu_pass_mark("clear", nullptr, s);
    if (g_traceFrame) trace_event("clear %s", trace_name(s).c_str());
    sync_clear_begin(s);
    bind_whole(s->img.pw, s->img.ph);
    for (uint32_t slice = first; slice < first + num; slice++) {
        DkImageView v;
        target_view(s, 0, slice, &v);
        dkCmdBufBindRenderTargets(R.cmd, nullptr, 0, &v);
        dkCmdBufClearDepthStencil(R.cmd, d, std::clamp(depth, 0.0f, 1.0f), st ? 0xFF : 0, uint8_t(stencil));
    }
    clear_done(s, d && num, num ? first + num - 1 : first);
    mark_gpu_written(s);
}

#ifdef NEXO_GENERIC
#include "generic_regions.inc"
static void copy_surface_impl(uint32_t srcAddr, uint32_t srcMip, uint32_t srcSlice, uint32_t dstAddr, uint32_t dstMip,
                              uint32_t dstSlice, const gx2::extra::Region* region) {
#else
void copy_surface(uint32_t srcAddr, uint32_t srcMip, uint32_t srcSlice, uint32_t dstAddr, uint32_t dstMip, uint32_t dstSlice) {
#endif
    ScopedTime timer{R.perf.surfaceCopyNs};
    R.perf.surfaceCopies++;
    R.counts.copies++;
    auto* s = reinterpret_cast<GX2Surface*>(mem::ptr(srcAddr));
    auto* d = reinterpret_cast<GX2Surface*>(mem::ptr(dstAddr));
    if (srcMip >= uint32_t(s->numLevels) || dstMip >= uint32_t(d->numLevels)) return;
    uint32_t sbase = level_address(s, srcMip), dbase = level_address(d, dstMip);
    uint32_t w = std::max<uint32_t>(uint32_t(s->width) >> srcMip, 1), h = std::max<uint32_t>(uint32_t(s->height) >> srcMip, 1);
    uint32_t dw = std::max<uint32_t>(uint32_t(d->width) >> dstMip, 1), dh = std::max<uint32_t>(uint32_t(d->height) >> dstMip, 1);
    uint32_t cw = std::min(w, dw), ch = std::min(h, dh);
#ifdef NEXO_GENERIC
    if (region) {
        cw = region->width;
        ch = region->height;
        if (!cw || !ch || uint64_t(region->sx) + cw > w || uint64_t(region->sy) + ch > h ||
            uint64_t(region->dx) + cw > dw || uint64_t(region->dy) + ch > dh) return;
    }
#endif
    // GPU-written source: copy on the GPU
    Surface* gpuSrc = nullptr;
    uint32_t gpuLevel = 0;
    for (Surface* image : S.list) {
        if (!image->gpuWritten) continue;
        uint32_t addr = image->addr;
        if (addr == sbase && image->width == w && image->height == h) {
            if (!gpuSrc || image->writeSeq > gpuSrc->writeSeq) { gpuSrc = image; gpuLevel = 0; }
        } else if (addr == uint32_t(s->imagePtr) && image->mips > srcMip && std::max(image->width >> srcMip, 1u) == w &&
                   std::max(image->height >> srcMip, 1u) == h)
            if (!gpuSrc || image->writeSeq > gpuSrc->writeSeq) { gpuSrc = image; gpuLevel = srcMip; }
    }
    if (gpuSrc) {
        const bool fromGamepad = gpuSrc->drcScanFrame != ~0ull && gamepad_only(gpuSrc);
        if (!fromGamepad) note_read(gpuSrc);
        gpu_pass_mark("copy", gpuSrc, nullptr);
        if (gpuSrc->img.type == DkImageType_3D || !gpuSrc->img.valid) return;
        SurfaceDesc dd;
        dd.addr = dbase;
        dd.width = dw;
        dd.height = dh;
        dd.pitch = d->pitch;
        dd.format = uint32_t(d->format.value());
        dd.tileMode = uint32_t(d->tileMode.value());
        dd.swizzle = d->swizzle;
        dd.isDepth = gpuSrc->isDepth;
        dd.dim = uint32_t(d->dim.value());
        dd.slices = std::max<uint32_t>(d->depth, 1);
        if (dd.dim == uint32_t(Latte::E_DIM::DIM_2D) || dd.dim == uint32_t(Latte::E_DIM::DIM_1D)) dd.slices = 1;
        auto* dst = find_or_create_surface(dd, true);
        if (!dst || !dst->img.valid) return;
        before_write(dst);
        fit_scale(dst, true);
        if (dst->fmt.image != gpuSrc->fmt.image && !srgb_twins(dst->format, gpuSrc->format)) {  // (twins: the same bytes)
            static int logged = 0;
            if (logged++ < 20)
                LOG("[dk] GX2CopySurface with format conversion is not supported (0x%X -> 0x%X)", gpuSrc->format, dd.format);
            return;
        }
        if (srcSlice >= gpuSrc->img.layers || dstSlice >= dst->img.layers) return;
#ifdef NEXO_GENERIC
        if (region) {
            if (!dst->gpuWritten && dst->scale == 1.0f) upload_surface(dst);
            if (!copy_subrect(gpuSrc, gpuLevel, srcSlice, dst, dstSlice, *region)) {
                static unsigned warnings = 0;
                if (warnings++ < 10) LOG("[dk] unsupported partial blit %X -> %X", gpuSrc->format, dst->format);
                return;
            }
            mark_gpu_written(dst);
            if (dst->writebackPending) guest_writeback();
            return;
        }
#endif
        if (gpuSrc == dst && gpuLevel == 0 && srcSlice == dstSlice) return;
        if (fromGamepad) dst->derivedFrom = gpuSrc;
        if (g_traceFrame) trace_event("copy %s level %u -> %s", trace_name(gpuSrc).c_str(), gpuLevel, trace_name(dst).c_str());
        if (gpuSrc != dst && gpuSrc->scale == dst->scale && !gpuSrc->fmt.depth) {
            const uint32_t pw = std::min(scaled_size(cw, dst->scale), std::max(gpuSrc->img.pw >> gpuLevel, 1u));
            const uint32_t ph = std::min(scaled_size(ch, dst->scale), std::max(gpuSrc->img.ph >> gpuLevel, 1u));
            transfer_begin();
            copy_image(gpuSrc, gpuLevel, gpuSrc->img.type == DkImageType_2D ? 0 : srcSlice, dst, 0,
                       dst->img.type == DkImageType_2D ? 0 : dstSlice, std::min(pw, dst->img.pw), std::min(ph, dst->img.ph), 1);
            transfer_end();
        } else  // depth (2D engine), the same image, or resampled between internal resolutions
            blit(gpuSrc, gpuLevel, srcSlice, cw, ch, dst, 0, dstSlice, cw, ch);
        mark_gpu_written(dst);
        if (dst->writebackPending) guest_writeback();  // the game reads it when GX2CopySurface returns
        return;
    }
    // CPU copy between guest layouts
    R.perf.cpuSurfaceCopies++;
    if (g_traceFrame) trace_event("CPU copy %08X -> %08X", sbase, dbase);
    uint32_t sx = 0, sy = 0, dx = 0, dy = 0;
#ifdef NEXO_GENERIC
    if (region) {
        sx = region->sx; sy = region->sy; dx = region->dx; dy = region->dy;
    }
#endif
    if (!cpu_copy::copy_texels(s, mem::ptr(sbase), srcMip, srcSlice, d, mem::ptr(dbase), dstMip, dstSlice, cw, ch,
                               sx, sy, dx, dy))
        return;
    for (Surface* image : S.list)
        if (image->addr == dbase) {
            if (image->gpuWritten) R.surfaceEpoch++;
            image->gpuWritten = false;
            guest_texture::discard(*image);
        }
}

#ifdef NEXO_GENERIC
void copy_surface(uint32_t src, uint32_t level, uint32_t slice, uint32_t dst, uint32_t dl, uint32_t ds) {
    copy_surface_impl(src, level, slice, dst, dl, ds, nullptr);
}
#endif

// ---------------------------------------------------------------- the TV picture
void copy_to_scan(uint32_t cb, uint32_t target) {
    ScopedTime timer{R.perf.scanNs};
    R.perf.scans++;
    R.counts.scans++;
    Surface* src = surface_from_color_buffer(cb);
#ifdef NEXO_GENERIC
    // OSScreen has no draw call. Upload only its private CPU snapshot, on
    // the render thread, before the existing TV and GamePad scan paths.
    if (src && src->tileMode == 1 && src->format == 0x1a && cafe_screen::scan_source(target, src->addr)) {
        if (src->width != (target == 1 ? 1280u : 854u) || src->height != (target == 1 ? 720u : 480u) ||
            src->pitch != (target == 1 ? 1280u : 896u) || src->slices != 1 || src->mips != 1) return;
        guest_texture::discard(*src);
        upload_surface(src);
        // OSScreen flips each display separately. Retain the other screen
        // until its next flip, even after present has consumed S.scanSrc.
        if (target == 4 && !S.scanSrc && S.tvSource && cafe_screen::scan_source(1, S.tvSource->addr))
            S.scanSrc = S.tvSource;
        if (target == 1 && S.drcScan && S.drcSource && cafe_screen::scan_source(4, S.drcSource->addr))
            S.drcScan->drcCopyFrame = R.frame;
    }
#endif
    // (this fork, #58) the picture shown, finished: FXAA here when this frame's HUD mark did not come
    if (src && !src->fmt.depth && src->img.valid && (g_padShown.load(std::memory_order_relaxed) ? target != 1 : target == 1))
        hud_mark_missed(src);
    if (g_traceFrame && target != 1) trace_event("GamePad scan copy of %s", trace_name(src).c_str());
    if (src && target != 1) {  // the GamePad picture: copied while it is drawn (gfxsw::gamepad_picture_drawn)
        if (src->drcScanFrame == ~0ull)
            LOG("[dk] GamePad picture: buffer %08X, %ux%u, format %X", src->addr, src->width, src->height, src->format);
        src->drcScanFrame = R.frame;
        // (copied at once: the game draws the next GamePad picture into the same buffer before presenting)
        if (gfxsw::gamepad_picture_drawn() && !src->fmt.depth && src->img.valid) {
            copy_scan(src, S.drcScan);
            S.drcScan->drcCopyFrame = R.frame;
        }
        S.drcSource = src;
    }
    if (target != 1) return;
    if (!src || src->fmt.depth || !src->img.valid) return;
    if (src->tvScanFrame == ~0ull)
        LOG("[dk] TV picture: buffer %08X, %ux%u, format %X (%s)", src->addr, src->width, src->height, src->format,
            src->fmt.srgb ? "sRGB" : "linear");
    src->tvScanFrame = R.frame;
    if (src->derivedFrom) src->derivedFrom->readFrame = R.frame;  // the TV shows what it was made from
    R.scanCopies++;
    if (g_traceFrame) trace_event("TV scan copy of %s", trace_name(src).c_str());
    // noted only: presenting reads src itself unless something writes to it first (scan_flush)
    S.tvSource = S.scanSrc = src;
}

Surface* shown_source() { return g_padShown.load(std::memory_order_relaxed) ? S.drcSource : S.tvSource; }

// the noted TV picture copied after all: src is about to change before the picture is shown
void scan_flush() {
    Surface* src = S.scanSrc;
    if (!src) return;
    S.scanSrc = nullptr;
    R.perf.scanBlits++;
    if (g_traceFrame) trace_event("TV picture copied from %s", trace_name(src).c_str());
    copy_scan(src, S.tvScan);
}

// src copied into a scan buffer (made again when src's size or format changes)
void copy_scan(Surface* src, std::unique_ptr<Surface>& scan) {
    if (!scan || scan->width != src->width || scan->height != src->height || scan->img.pw != src->img.pw ||
        scan->img.ph != src->img.ph || scan->fmt.image != src->fmt.image) {
        if (scan) destroy_surface_image(scan.get());
        scan = std::make_unique<Surface>();
        scan->width = src->width;
        scan->height = src->height;
        scan->format = src->format;
        scan->fmt = src->fmt;
        scan->gpuWritten = true;
        scan->renderTarget = true;
        scan->scale = src->scale;  // presenting scales it to the window
        create_surface_image_or_reset(scan);
    }
    transfer_begin();
    copy_image(src, 0, 0, scan.get(), 0, 0, std::min(src->img.pw, scan->img.pw), std::min(src->img.ph, scan->img.ph), 1);
    transfer_end();
    mark_gpu_written(scan.get());
}

PresentSource present_source() {
    PresentSource p;
    Surface* const s = S.scanSrc ? S.scanSrc : S.tvScan.get();
    if (!s || !s->img.valid) return p;
    p.surface = s;
    p.pw = s->img.pw;
    p.ph = s->img.ph;
    p.width = s->width;
    p.height = s->height;
    p.srgb = s->fmt.srgb;
    // the reserved slot gets the picture's default view when it changes; the previous frame's present
    // pass may still read the slot: its draws finish first. The image is told apart by its address, size
    // and format: a rescaled picture (internal resolution) or a new image in freed heap memory can have the
    // address of the one written before
    static DkGpuAddr written = DK_GPU_ADDR_INVALID;
    static DkImageFormat writtenFormat = DkImageFormat_None;
    static uint32_t writtenW = 0, writtenH = 0;
    const DkGpuAddr addr = dkImageGetGpuAddr(&s->img.image);
    if (addr != written || s->fmt.image != writtenFormat || s->img.pw != writtenW || s->img.ph != writtenH) {
        dkCmdBufBarrier(R.cmd, DkBarrier_Primitives, 0);
        DkImageView v;
        dkImageViewDefaults(&v, &s->img.image);
        image_descriptor_write(kPresentImageId, v);
        written = addr;
        writtenFormat = s->fmt.image;
        writtenW = s->img.pw;
        writtenH = s->img.ph;
        static int logged = 0;  // (internal resolution changes repeat it)
        if (logged++ < 40)
            LOG("[dk] presenting %s: %ux%u pixels, %s", s == S.tvScan.get() ? "the TV scan copy" : "the TV buffer itself",
                p.pw, p.ph, describe(s).c_str());
    }
    // the picture's rendering finished and visible to the present pass's sampling
    dkCmdBufBarrier(R.cmd, DkBarrier_Fragments, DkInvalidateFlags_Image);
    commit_descriptors();
    return p;
}

PresentSource gamepad_source() {
    PresentSource p;
    p.imageId = kGamepadImageId;
    Surface* const s = S.drcScan.get();
    // a copy made in the last few frames (the game may skip a GamePad picture now and then)
    if (!gfxsw::gamepad_picture_drawn() || !s || !s->img.valid || R.frame - s->drcCopyFrame > 30) return p;
    p.surface = s;
    p.pw = s->img.pw;
    p.ph = s->img.ph;
    p.width = s->width;
    p.height = s->height;
    p.srgb = s->fmt.srgb;
    static DkGpuAddr written = DK_GPU_ADDR_INVALID;  // (as present_source)
    static DkImageFormat writtenFormat = DkImageFormat_None;
    static uint32_t writtenW = 0, writtenH = 0;
    const DkGpuAddr addr = dkImageGetGpuAddr(&s->img.image);
    if (addr != written || s->fmt.image != writtenFormat || s->img.pw != writtenW || s->img.ph != writtenH) {
        dkCmdBufBarrier(R.cmd, DkBarrier_Primitives, 0);
        DkImageView v;
        dkImageViewDefaults(&v, &s->img.image);
        image_descriptor_write(kGamepadImageId, v);
        written = addr;
        writtenFormat = s->fmt.image;
        writtenW = s->img.pw;
        writtenH = s->img.ph;
        LOG("[dk] GamePad screen: %ux%u pixels, %s", p.pw, p.ph, describe(s).c_str());
    }
    dkCmdBufBarrier(R.cmd, DkBarrier_Fragments, DkInvalidateFlags_Image);
    commit_descriptors();
    return p;
}

// ---------------------------------------------------------------- invalidation
namespace {
// Guest byte ranges of every surface (base level, and the mip chain when it is elsewhere), sorted by
// start, with the running maximum of the ends: an invalidated range only visits the surfaces it can
// touch. Rebuilt when surfaces are added.
struct GuestRanges {
    struct Range {
        uint64_t start, end;
        Surface* s;
    };
    std::vector<Range> ranges;
    std::vector<uint64_t> maxEnd;  // maxEnd[i] = max(ranges[0..i].end)
    size_t built = ~size_t(0);
    void update() {
        if (built == S.list.size()) return;
        built = S.list.size();
        ranges.clear();
        for (Surface* s : S.list) {
            if (s->addr >= 0xF4000000 && s->addr < 0xF6000000) continue;  // render targets in MEM1
            auto& g = layout(s);
            uint64_t bytes = std::max<uint64_t>(g.info[0].surfSize, uint64_t(s->pitch) * s->height * s->fmt.bytesPerBlock);
            if (s->addr) ranges.push_back({s->addr, uint64_t(s->addr) + bytes, s});
            if (s->mipAddr && s->mips > 1) {
                uint64_t lo = ~0ull, hi = 0;
                for (uint32_t level = 1; level < s->mips; ++level) {
                    lo = std::min<uint64_t>(lo, g.levels[level].address);
                    hi = std::max<uint64_t>(hi, uint64_t(g.levels[level].address) + g.info[level].surfSize);
                }
                if (lo < hi) ranges.push_back({lo, hi, s});
            }
        }
        std::sort(ranges.begin(), ranges.end(), [](const Range& a, const Range& b) { return a.start < b.start; });
        maxEnd.resize(ranges.size());
        uint64_t m = 0;
        for (size_t i = 0; i < ranges.size(); i++) maxEnd[i] = m = std::max(m, ranges[i].end);
    }
} guestRanges;
}  // namespace

void invalidate(uint32_t flags, uint32_t addr, uint32_t size) {
    ScopedTime timer{R.perf.invalidateNs};
    R.perf.invalidates++;
    R.counts.invalidates++;
    if (flags & 0x5) R.streamGen++;  // attribute buffers or uniform blocks
    if (!(flags & 2) || size >= 0x10000000) return;
    const uint64_t begin = addr, end = uint64_t(addr) + size;
    guestRanges.update();
    auto& rs = guestRanges.ranges;
    // first range whose running maximum end passes the start; stop at ranges starting past the end
    size_t i = size_t(std::upper_bound(guestRanges.maxEnd.begin(), guestRanges.maxEnd.end(), begin) - guestRanges.maxEnd.begin());
    for (; i < rs.size() && rs[i].start < end; i++) {
        if (rs[i].end <= begin) continue;
        Surface* s = rs[i].s;
        if (s->gpuWritten || (s->dirty && s->lastCheckedFrame == ~0ull)) continue;
        s->dirty = true;
        s->lastCheckedFrame = ~0ull;
    }
}

void ss_reset_surfaces() {
    for (Surface* s : S.list) guest_texture::discard(*s);
}

// ---------------------------------------------------------------- the null texture, frame start, stats
uint32_t null_image_id() {
    static Surface* null = nullptr;
    if (!null) {
        static Surface n;
        n.width = n.height = 1;
        n.format = 0x1A;
        n.fmt = format_info(0x1A, false);
        n.gpuWritten = true;
        make_image(&n, n.img, 1, 1);
        // transparent black: 4 zero bytes copied in
        const Staging st = staging_alloc(4);
        memset(st.cpu, 0, 4);
        transfer_begin();
        DkImageView v = transfer_view(n.img, 0);
        const DkCopyBuf src = {st.gpu, 4, 4};
        const DkImageRect rect = {0, 0, 0, 1, 1, 1};
        dkCmdBufCopyBufferToImage(R.cmd, &src, &v, &rect, 0);
        transfer_end();
        null = &n;
        LOG("[dk] null texture: image descriptor %u (transparent black, 1x1)", n.img.imageId);
    }
    return null->img.imageId;
}

namespace {
// Every supported GX2 format's image layouts with the flags the surfaces would use (render target and
// sampled), once at the first frame: deko3d's debug library ends the game right here, readably, when the
// format table gives a format a flag deko3d does not allow, instead of at the first surface of that format.
void self_check() {
    struct Seen {
        DkImageFormat f;
        bool depth;
    };
    std::vector<Seen> seen;
    int layouts = 0;
    LOG("[dk] surfaces self-check: image layouts of every supported GX2 format (a deko3d error right after this line: "
        "gfx/deko/formats.cpp gives a format a flag deko3d does not allow)");
    log_flush();
    static const uint32_t variants[] = {0, 0x100, 0x200, 0x300, 0x400};
    for (int depth = 0; depth < 2; depth++)
        for (uint32_t hw = 0; hw < 0x40; hw++)
            for (uint32_t v : variants) {
                if (depth && v) continue;
                const uint32_t fmt = hw | v | (depth ? 0x800 : 0);
                const FormatInfo f = format_lookup(fmt, depth);  // (quiet: no line per unsupported format)
                if (f.image == DkImageFormat_None) continue;
                bool dup = false;
                for (auto& s : seen) dup |= s.f == f.image && s.depth == bool(depth);
                if (dup) continue;
                seen.push_back({f.image, bool(depth)});
                for (int rt = 0; rt < 2; rt++)
                    for (DkImageType type : {DkImageType_2D, DkImageType_2DArray, DkImageType_Cubemap, DkImageType_3D}) {
                        if (f.depth && type == DkImageType_3D) continue;
                        DkImageLayoutMaker m;
                        dkImageLayoutMakerDefaults(&m, R.device);
                        m.type = type;
                        m.flags = image_flags(f, type, rt);
                        m.format = f.image;
                        m.dimensions[0] = m.dimensions[1] = 64;
                        m.dimensions[2] = type == DkImageType_2D ? 1 : type == DkImageType_Cubemap ? 6 : 4;
                        m.mipLevels = 2;
                        DkImageLayout l;
                        dkImageLayoutInitialize(&l, &m);
                        layouts++;
                    }
            }
    LOG("[dk] surfaces self-check passed: %zu image formats, %d layouts; upload staging %u MiB", seen.size(), layouts,
        kStagingSize >> 20);
}

void surface_stats() {
    static auto lastAt = std::chrono::steady_clock::now();
    static Renderer::Perf last;
    static StagingStats lastStaging;
    const auto now = std::chrono::steady_clock::now();
    if (now - lastAt < std::chrono::seconds(5)) return;
    const double secs = std::chrono::duration<double>(now - lastAt).count();
    lastAt = now;
    const Renderer::Perf& p = R.perf;
    size_t total, targets, count;
    surface_memory(total, targets, count);
    uint32_t images = 0, samplers = 0;
    descriptor_usage(images, samplers);
    const StagingStats& st = g_stagingStats;
    auto ms = [&](uint64_t ns) { return double(ns) / 1e6 / secs; };
    // R.perf goes back to zero after backend.cpp's own 5 s report (not in step with this one): a counter
    // that went down counts from zero, not as a wrapped-around difference
    auto d = [](uint64_t now, uint64_t before) { return now >= before ? now - before : now; };
    LOG("[dk] surfaces: %zu (%.1f MiB, render targets %.1f MiB); uploads %llu (%.1f MiB, %.1f ms/s), staging %.1f MiB/s, "
        "%llu waits (%.1f ms), %llu new spill pages; clears %llu (%.1f ms/s), copies %llu (%llu by the CPU, %.1f ms/s), "
        "scan copies %llu (%llu made), feedback copies %llu, invalidates %llu (%.1f ms/s); descriptors: %u images, "
        "%u samplers; evicted textures %llu (idle %llu, %.1f MiB; memory full %llu, %.1f MiB, so far), %llu restored",
        count, double(total) / 1048576.0, double(targets) / 1048576.0, (unsigned long long)d(p.uploads, last.uploads),
        double(d(p.uploadBytes, last.uploadBytes)) / 1048576.0, ms(d(p.uploadNs, last.uploadNs)),
        double(st.bytes - lastStaging.bytes) / 1048576.0 / secs, (unsigned long long)(st.waits - lastStaging.waits),
        double(st.waitNs - lastStaging.waitNs) / 1e6, (unsigned long long)(st.pages - lastStaging.pages),
        (unsigned long long)d(p.clears, last.clears), ms(d(p.clearNs, last.clearNs)),
        (unsigned long long)d(p.surfaceCopies, last.surfaceCopies), (unsigned long long)d(p.cpuSurfaceCopies, last.cpuSurfaceCopies),
        ms(d(p.surfaceCopyNs, last.surfaceCopyNs)), (unsigned long long)d(p.scans, last.scans),
        (unsigned long long)d(p.scanBlits, last.scanBlits), (unsigned long long)d(p.feedbackCopies, last.feedbackCopies),
        (unsigned long long)d(p.invalidates, last.invalidates), ms(d(p.invalidateNs, last.invalidateNs)), images, samplers,
        (unsigned long long)g_evict.out, (unsigned long long)g_evict.idle, double(g_evict.idleBytes) / 1048576.0,
        (unsigned long long)g_evict.pressure, double(g_evict.pressureBytes) / 1048576.0,
        (unsigned long long)g_evict.restores);
    last = p;
    lastStaging = st;
}
}  // namespace

void surfaces_frame_start() {
    static bool checked = false;
    if (!checked) {
        checked = true;
        self_check();
    }
    descriptors_frame_start();
    staging_retire();
    g_transferWork = ~0ull;  // the previous frame's present pass may still read what a transfer writes
    // the previous frame was presented: its TV buffer gets a copy only if the game copies it again
    S.scanSrc = nullptr;
    if (S.tvSource) S.tvSource->hudFull = false;
    if (S.drcSource) S.drcSource->hudFull = false;
    if (g_fxaaImage.valid && (!fxaa_enabled() || R.frame - g_fxaaImageUsed > kFxaaImageIdle)) {
        LOG("[dk] FXAA: its %ux%u image freed (%s)", g_fxaaImage.pw, g_fxaaImage.ph,
            fxaa_enabled() ? "unused at full resolution for a while" : "FXAA off");
        free_image(g_fxaaImage);
    }
    evict_idle();
    surface_stats();
}

size_t surface_structs() { return S.list.size(); }

void surface_memory(size_t& total, size_t& targets, size_t& count) {
    total = targets = count = 0;
    for (const Surface* s : S.list) {
        if (!s->img.valid) continue;
        size_t bytes = s->img.mem.size + (s->twin.valid ? s->twin.mem.size : 0);
        total += bytes;
        if (s->renderTarget || s->gpuWritten) targets += bytes;
        count++;
    }
    if (g_fxaaImage.valid) {  // (FXAA's second image: a render target of the TV buffer's size)
        total += g_fxaaImage.mem.size;
        targets += g_fxaaImage.mem.size;
    }
}

}  // namespace gfxdk

#ifdef NEXO_GENERIC
void gx2::extra::copy_region(uint32_t src, uint32_t level, uint32_t slice,
                             uint32_t dst, uint32_t dl, uint32_t ds, const gx2::extra::Region& rect) {
    try {
        gfxdk::begin_commands();
        gfxdk::copy_surface_impl(src, level, slice, dst, dl, ds, &rect);
    } catch (const std::exception& e) {
        static uint32_t warnings = 0;
        if (warnings++ < 10) LOG("[dk] partial surface copy skipped: %s", e.what());
    }
}
#endif

namespace gfxsw {
uint64_t texture_idle_frames() { return gfxdk::g_idleFrames.load(std::memory_order_relaxed); }
void set_texture_idle_frames(uint64_t frames) {
    gfxdk::g_idleFrames.store(frames, std::memory_order_relaxed);
    LOG("[dk] texture eviction: unused for %llu frames%s", (unsigned long long)frames, frames ? "" : " (off: only under memory pressure)");
}
void evict_textures_now() { gfxdk::g_evictNow.store(true, std::memory_order_relaxed); }
std::string texture_eviction_report() {
    char t[160];
    snprintf(t, sizeof t, "textures evicted now %llu, restored %llu; idle frames %llu",
             (unsigned long long)gfxdk::g_evictOut.load(std::memory_order_relaxed),
             (unsigned long long)gfxdk::g_evictRestores.load(std::memory_order_relaxed),
             (unsigned long long)texture_idle_frames());
    return t;
}
}  // namespace gfxsw
