// Generic GX2 service entry points for the native renderer.
namespace gx2::extra {
static std::atomic_uint debug_mode{0}, verifier{0};
static std::atomic_bool debug_capture{false};

static void tag(Cpu* c) {
    if (!debug_mode.load(std::memory_order_relaxed) && !debug_capture.load(std::memory_order_relaxed)) return;
    static std::atomic_uint lines{0};
    if (lines.fetch_add(1, std::memory_order_relaxed) >= 48) return;
    // A guest format string must never be treated as a native format string.
    char label[97]{};
    const uint32_t p = arg(c, 0);
    for (uint32_t i = 0; i < sizeof(label) - 1 && resources::valid(p, i + 1); ++i) {
        const auto ch = *mem::ptr(p + i);
        if (!ch) break;
        label[i] = ch >= 32 && ch < 127 ? char(ch) : '?';
    }
    if (label[0]) LOG("[gx2] marker %s", label);
}

static bool surface(uint32_t p, uint32_t level, uint32_t slice) {
    const auto* s = resources::descriptor(p);
    if (!s || level >= 14 || level >= s->numLevels || !resources::supported(*s)) return false;
    const auto slices = s->dim.value() == Latte::E_DIM::DIM_3D ?
        std::max(uint32_t(s->depth) >> level, 1u) : std::max(uint32_t(s->depth), 1u);
    return slice < slices && resources::region(*s, int32_t(level)).size;
}

static void copy(uint32_t src, uint32_t level, uint32_t slice, uint32_t dst, uint32_t dlevel,
                 uint32_t dslice, const Region* rect = nullptr) {
    std::vector<uint32_t> words;
    words.reserve(2 * kSurfaceWords + 10);
    put_struct(words, src, kSurfaceWords);
    words.insert(words.end(), {level, slice});
    put_struct(words, dst, kSurfaceWords);
    words.insert(words.end(), {dlevel, dslice});
    if (rect)
        words.insert(words.end(), {rect->sx, rect->sy, rect->dx, rect->dy, rect->width, rect->height});
    emit(rect ? OP_COPY_REGION : OP_COPY_SURFACE, words.data(), uint32_t(words.size()));
}
static void finish_copy() {
    if (!recording_display_list()) {
        BlockingScope scope;
        render_sync(kSyncCopySurface);
    }
}
static void resolve(Cpu* c) {
    // Both color and depth views start with GX2Surface, viewMip, viewFirstSlice.
    const uint32_t src = arg(c, 0), dst = arg(c, 1);
    if (!resources::valid(src, 0x80) || (src & 3)) return;
    const uint32_t level = ld32(src + 0x74), slice = ld32(src + 0x78);
    const uint32_t dlevel = arg(c, 2), dslice = arg(c, 3);
    if (!surface(src, level, slice) || !surface(dst, dlevel, dslice)) return;
    // Deko uses single-sampled render targets. Resolve the rendered view via
    // the same GPU-copy path used for game-owned copies of active surfaces.
    copy(src, level, slice, dst, dlevel, dslice);
    finish_copy();
}
} // namespace gx2::extra

HLE(gx2, GX2GetSystemTVAspectRatio) { ret(c, gx2::display::tv_aspect); }
HLE(gx2, GX2GetSystemTVScanMode) { ret(c, gx2::display::tv_resolution); }
HLE(gx2, GX2GetDisplayListWriteStatus) { ret(c, recording_display_list()); }
HLE(gx2, GX2SetStreamOutEnable) { set_reg(mmVGT_STRMOUT_EN, arg(c, 0) ? 1u : 0u); }
HLE(gx2, GX2SetPointLimits) {
    auto point = [](float size) {
        return size > 0.0f ? uint32_t(std::min(size * 8.0f, 65535.0f)) : 0u;
    };
    set_reg(REGADDR::PA_SU_POINT_MINMAX, point(farg(c, 0)) | (point(farg(c, 1)) << 16));
}
HLE(gx2, GX2SetMinTessellationLevel) { set_reg(mmVGT_HOS_MIN_TESS_LEVEL, fbits(farg(c, 0))); }
HLE(gx2, GX2SetMaxTessellationLevel) { set_reg(mmVGT_HOS_MAX_TESS_LEVEL, fbits(farg(c, 0))); }
HLE(gx2, GX2SetTessellation) {
    const uint32_t mode = arg(c, 0);
    set_reg(mmVGT_HOS_CNTL, mode & 3);
    set_reg(mmVGT_GROUP_PRIM_TYPE, mode ? arg(c, 1) & 0x1F : 0);
    static std::atomic_bool reported{false};
    if (mode && !reported.exchange(true))
        LOG("[gx2] active tessellation mode %u needs a patch shader", mode);
}

HLE(gx2, GX2DrawIndexedImmediateEx) {
    const uint32_t type = arg(c, 2), count = arg(c, 1), base = arg(c, 3);
    const uint32_t width = type == 0 || type == 4 ? 2 : type == 1 || type == 9 ? 4 : 0;
    if (!width || !count || count > extra::max_inline / width || !resources::valid(base, count * width)) return;
    // Unlike DrawIndexedEx, callers can reuse the index memory immediately.
    std::vector<uint32_t> payload(5 + (count * width + 3) / 4);
    payload[0] = arg(c, 0); payload[1] = count; payload[2] = type;
    payload[3] = arg(c, 4); payload[4] = arg(c, 5);
    memcpy(payload.data() + 5, mem::ptr(base), count * width);
    emit(OP_DRAW_IMMEDIATE, payload.data(), uint32_t(payload.size()));
}

HLE(gx2, GX2ResolveAAColorBuffer) { extra::resolve(c); }
HLE(gx2, GX2ConvertDepthBufferToTextureSurface) { extra::resolve(c); }
HLE(gx2, GX2CopySurfaceEx) {
    const uint32_t src = arg(c, 0), level = arg(c, 1), slice = arg(c, 2);
    const uint32_t dst = arg(c, 3), dlevel = arg(c, 4), dslice = arg(c, 5);
    if (!extra::surface(src, level, slice) || !extra::surface(dst, dlevel, dslice)) return;
    const uint32_t n = arg(c, 6);
    if (!n) {
        extra::copy(src, level, slice, dst, dlevel, dslice);
        extra::finish_copy();
        return;
    }
    if (n > 4096 || !resources::valid(c->r[1], 12)) return;
    const uint32_t rects = arg(c, 7), points = ld32(c->r[1] + 8);
    if (!resources::valid(rects, n * 16) || (points && !resources::valid(points, n * 8))) return;
    const auto* a = resources::descriptor(src);
    const auto* b = resources::descriptor(dst);
    const auto sw = std::max(1u, uint32_t(a->width) >> level), sh = std::max(1u, uint32_t(a->height) >> level);
    const auto dw = std::max(1u, uint32_t(b->width) >> dlevel), dh = std::max(1u, uint32_t(b->height) >> dlevel);
    for (uint32_t i = 0; i < n; ++i) {
        const uint32_t r = rects + i * 16, d = points + i * 8;
        extra::Region rect{};
        if (!extra::clip(rect, int32_t(ld32(r)), int32_t(ld32(r + 4)), int32_t(ld32(r + 8)), int32_t(ld32(r + 12)),
                         points ? int32_t(ld32(d)) : 0, points ? int32_t(ld32(d + 4)) : 0, sw, sh, dw, dh))
            continue;
        const bool full = !(rect.sx | rect.sy | rect.dx | rect.dy) &&
                          rect.width == std::min(sw, dw) && rect.height == std::min(sh, dh);
        extra::copy(src, level, slice, dst, dlevel, dslice, full ? nullptr : &rect);
    }
    extra::finish_copy();
}

HLE(gx2, GX2SetGPUFence) {
    const uint32_t p = arg(c, 0), op = arg(c, 2);
    if (!(p & 3) && resources::valid(p, 4) && op && op < 7)
        emit(OP_GPU_FENCE, {p, arg(c, 1), op, arg(c, 3)});
}
HLE(gx2, GX2QueryBegin) {
    const uint32_t p = arg(c, 1);
    if (arg(c, 0) > 3 || !resources::valid(p, 64) || (p & 7)) return;
    if (arg(c, 0) < 2 && !recording_display_list()) {
#ifdef __SWITCH__
        // A CPU reset can overtake a previous report still in the render queue.
        extra::query_prepare(p);
        emit(OP_QUERY_MARK, {p, arg(c, 0), 2});
        return;
#else
        extra::clear_query(mem::ptr(p));
#endif
    }
    emit(OP_QUERY_MARK, {p, arg(c, 0), 0});
}
HLE(gx2, GX2QueryEnd) {
    const uint32_t p = arg(c, 1);
    if (arg(c, 0) <= 3 && resources::valid(p, 64) && !(p & 7))
        emit(OP_QUERY_MARK, {p, arg(c, 0), 1});
}
HLE(gx2, GX2QueryGetOcclusionResult) {
    const uint32_t p = arg(c, 0), dest = arg(c, 1);
    if (!resources::valid(p, 64) || !resources::valid(dest, 8) || (p & 7)) {
        extra::query_reads.invalid.fetch_add(1, std::memory_order_relaxed);
        ret(c, 0);
        return;
    }
    uint64_t delta = 0;
    if (!extra::read_samples(mem::ptr(p), delta, false)) {
        BlockingScope scope;
        emit_host(OP_QUERY_READ, {p});
        render_sync(kSyncDrawDone);
        if (!extra::read_samples(mem::ptr(p), delta, true)) { ret(c, 0); return; }
    }
    st64(dest, delta);
    ret(c, 1);
}

// The guest capture client and local marker logging are independent.
HLE(gx2, GX2SetDebugMode) { ret(c, extra::debug_mode.exchange(arg(c, 0))); }
HLE(gx2, GX2SetVerifyCallback) { ret(c, extra::verifier.exchange(arg(c, 0))); }
HLE(gx2, GX2DebugCaptureStart) { extra::debug_capture.store(true); gx2::capture::immediate(c, true); }
HLE(gx2, GX2DebugCaptureEnd) { extra::debug_capture.store(false); gx2::capture::immediate(c, false); }
HLE(gx2, GX2DebugTagUserString) { extra::tag(c); }
HLE(gx2, GX2DebugTagUserStringVA) { extra::tag(c); }
HLE(gx2, GX2Shutdown) {
    gx2::capture::reset(c);
    gx2::display::stopping.store(true);
    gx2::display::main_core.store(UINT32_MAX);
    gx2::events::reset();
    BlockingScope scope;
    emit_host(OP_CONDITIONAL, {});
    emit_host(OP_DRAW_DONE, {1});
    render_sync(kSyncShutdown);
    // A queued user timestamp may have retired after events::reset().
    // Its interrupt belongs only to the device being shut down.
    gx2::display::pending_pipe_events.clear();
    gx2::display::reset_gamma();
    gx2::scan::reset();
    {
        std::lock_guard lk(last_scan_mutex);
        for (auto& cb : last_scan) cb = {};
    }
    extra::debug_capture.store(false);
    extra::debug_mode.store(0);
    extra::verifier.store(0);
}
