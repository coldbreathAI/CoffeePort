// SPDX-License-Identifier: MPL-2.0
// Guest scan buffers are distinct from the last rendered source. A title
// can draw into its own configured scan buffer and then mark that copy.
// Signatures: Cemu GX2.cpp, GX2_RenderTarget.cpp. Geometry and flags:
// Decaf gx2_display.cpp. Use the same Latte layout as GX2 surface creation.
namespace gx2::scan {
struct Output {
    GX2::GX2ColorBuffer buffer{};
    uint32_t count = 0;
    uint32_t total = 0;
};
static std::mutex guard;
static Output outputs[2];

static Output describe(bool pad, uint32_t mode, uint32_t format, uint32_t count) {
    if ((!pad && (!mode || mode > 5)) || !count || count > 3) return {};
    // Restrict color register synthesis to actual display formats.
    switch (format) {
        case 0x08: case 0x19: case 0x1a: case 0x1b: case 0x41a: break;
        default: return {};
    }
    Output desc{};
    auto& buffer = desc.buffer;
    auto& s = buffer.surface;
    s.dim = Latte::E_DIM::DIM_2D;
    s.width = pad || mode == 2 ? 854 : mode == 1 ? 640 : mode == 5 ? 1920 : 1280;
    s.height = pad || mode <= 2 ? 480 : mode == 5 ? 1080 : 720;
    s.depth = 1;
    s.numLevels = 1;
    s.format = Latte::E_GX2SURFFMT(format);
    s.resFlag = 3;
    buffer.viewNumSlices = 1;
    gx2calc::CalcSurfaceSizeAndAlignment(&s);
    if (!s.imageSize || s.imageSize > (16u << 20)) return {};
    GX2::GX2InitColorBufferRegs(&buffer);
    s.resFlag = 11;
    desc.count = count;
    desc.total = uint32_t(s.imageSize) * count;
    return desc;
}
static void calculate(Cpu* c, bool pad) {
    const auto out = arg(c, 3), scale = arg(c, 4);
    if ((out & 3) || !resources::guest_range(out, 4) ||
        (scale && ((scale & 3) || !resources::guest_range(scale, 4)))) return;
    const auto desc = describe(pad, arg(c, 0), arg(c, 1), arg(c, 2));
    st32(out, desc.total);
    if (scale) st32(scale, 0);
}
static void set(Cpu* c, bool pad) {
    const uint32_t data = arg(c, 0), bytes = arg(c, 1);
    auto desc = describe(pad, arg(c, 2), arg(c, 3), arg(c, 4));
    if ((data & 255) || !desc.total || bytes < desc.total || !resources::guest_range(data, bytes))
        desc = {};
    else
        desc.buffer.surface.imagePtr = data;
    std::lock_guard lk(guard);
    outputs[pad] = desc;
}
static void reset() {
    std::lock_guard lk(guard);
    for (auto& output : outputs) output = {};
}
static bool current(uint32_t target, GX2::GX2ColorBuffer& out) {
    if (target != 1 && target != 4) return false;
    std::lock_guard lk(guard);
    const auto& desc = outputs[target == 4];
    if (!desc.count) return false;
    out = desc.buffer;
    return true;
}
} // namespace gx2::scan

HLE(gx2, GX2GetCurrentScanBuffer) {
    const uint32_t target = arg(c, 0), out = arg(c, 1);
    GX2::GX2ColorBuffer buffer{};
    if (!(out & 3) && gx2::resources::guest_range(out, sizeof buffer)) {
        gx2::scan::current(target, buffer);
        std::memcpy(mem::ptr(out), &buffer, sizeof buffer);
    }
    ret(c, 0);
}
HLE(gx2, GX2MarkScanBufferCopied) {
    GX2::GX2ColorBuffer buffer{};
    const auto target = arg(c, 0);
    if (gx2::scan::current(target, buffer)) {
        // Preserve the submitted descriptor even when the guest immediately
        // changes its configured scan buffer or a display list is recording.
        constexpr auto words = sizeof buffer / 4;
        uint32_t p[words + 1]{};
        std::memcpy(p, &buffer, sizeof buffer);
        p[words] = target;
        gx2::emit(gx2::OP_COPY_TO_SCAN, p, words + 1);
    }
    ret(c, 0);
}
