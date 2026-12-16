// GPU-written partial copies preserve both the source and destination origins.
// The caller has clipped all coordinates to the corresponding guest mip views.
static bool copy_subrect(Surface* src, uint32_t level, uint32_t srcSlice, Surface* dst, uint32_t dstSlice,
                         const gx2::extra::Region& region) {
    if (src == dst && !level) {
        if (srcSlice == dstSlice && region.sx == region.dx && region.sy == region.dy) return true;
        src = feedback_copy(src);
    }
    if (!src || !src->img.valid || !dst->img.valid || src == dst) return false;
    auto bounds = [](const Surface* s, uint32_t level, uint32_t slice, uint32_t x, uint32_t y,
                     uint32_t w, uint32_t h) {
        const auto scale = [s](uint32_t v) { return v ? scaled_size(v, s->scale) : 0u; };
        const uint32_t right = std::min(scale(x + w), std::max(s->img.pw >> level, 1u));
        const uint32_t bottom = std::min(scale(y + h), std::max(s->img.ph >> level, 1u));
        x = scale(x); y = scale(y);
        return DkImageRect{x, y, s->img.type == DkImageType_2D ? 0u : slice,
                           right > x ? right - x : 0u, bottom > y ? bottom - y : 0u, 1};
    };
    auto sr = bounds(src, level, srcSlice, region.sx, region.sy, region.width, region.height);
    auto dr = bounds(dst, 0, dstSlice, region.dx, region.dy, region.width, region.height);
    if (!sr.width || !sr.height || !dr.width || !dr.height) return false;
    DkImageView sv = transfer_view(src->img, level), dv = transfer_view(dst->img, 0);
    if (!src->fmt.compressed && same_2d_class(src, dst)) {
        const bool linear = !src->fmt.depth && src->fmt.kind == FormatInfo::FLOAT &&
                            (sr.width != dr.width || sr.height != dr.height);
        transfer_begin();
        dkCmdBufBlitImage(R.cmd, &sv, &sr, &dv, &dr, linear ? DkBlitFlag_FilterLinear : DkBlitFlag_FilterNearest, 0);
    } else {
        if (sr.width != dr.width || sr.height != dr.height || src->fmt.depth ||
            src->fmt.image != dst->fmt.image || (sr.z && !is_layered(src->img.type))) return false;
        if (src->fmt.compressed) {
            if ((sr.x | sr.y | dr.x | dr.y) & 3) return false;
            sr.x /= 4; sr.y /= 4; dr.x /= 4; dr.y /= 4;
            sr.width = dr.width = (sr.width + 3) / 4;
            sr.height = dr.height = (sr.height + 3) / 4;
        }
        sv.layerOffset = uint16_t(sr.z);
        sr.z = 0;
        transfer_begin();
        dkCmdBufCopyImage(R.cmd, &sv, &sr, &dv, &dr, 0);
    }
    depth_changed(dst);
    transfer_end();
    return true;
}
