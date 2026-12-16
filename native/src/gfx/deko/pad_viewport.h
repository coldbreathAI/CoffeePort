#pragma once

#include <algorithm>
#include <cmath>
#include "../../nexo_display.h"

namespace gfxdk {
// Pixel coordinates of the actual DRC image, including any black bars around it.
// One snapshot carries the window size too, since it can change when docking.
struct PadViewport {
    int x = 0, y = 0, w = 0, h = 0, winW = 0, winH = 0;

    explicit operator bool() const { return w > 0 && h > 0 && winW > 0 && winH > 0; }

    bool touch(float sx, float sy, float& tx, float& ty) const {
        if (!*this || !(sx >= 0 && sx < 1 && sy >= 0 && sy < 1)) return false;
        const float u = sx * float(winW) - float(x);
        const float v = sy * float(winH) - float(y);
        if (!(u >= 0 && u < w && v >= 0 && v < h)) return false;
        tx = u / float(w);
        ty = v / float(h);
        return true;
    }

    // The cursor is a 3x5 glyph plus one transparent pixel on every side.
    bool cursor(float tx, float ty, int& left, int& top, int& scale) const {
        scale = std::max(2, h / 200);
        const int dw = 5 * scale, dh = 7 * scale;
        if (w < dw || h < dh || !(tx >= 0 && tx <= 1 && ty >= 0 && ty <= 1)) return false;
        left = x + std::clamp(int(std::lround(tx * float(w))) - dw / 2, 0, w - dw);
        top = y + std::clamp(int(std::lround(ty * float(h))) - dh / 2, 0, h - dh);
        return true;
    }
};

struct PictureSize {
    uint32_t width = 0, height = 0;
    explicit operator bool() const { return width && height; }
};

// Keep the aspect of the actual scan buffer, including 4:3 and 854x480.
inline PadViewport fit_picture(PadViewport area, PictureSize source, bool bottomRight = false) {
    if (!area || !source) return {};
    int w = area.w, h = area.h;
    if (uint64_t(source.width) * h > uint64_t(source.height) * w)
        h = int((uint64_t(w) * source.height + source.width / 2) / source.width);
    else
        w = int((uint64_t(h) * source.width + source.height / 2) / source.height);
    const int divisor = bottomRight ? 1 : 2;
    return {area.x + (area.w - w) / divisor, area.y + (area.h - h) / divisor,
            w, h, area.winW, area.winH};
}

struct Composition {
    PadViewport tv, pad;
};

inline Composition arrange(nexo_display::Layout layout, int winW, int winH, PictureSize tv, PictureSize pad) {
    using nexo_display::Layout;
    const PadViewport window{0, 0, winW, winH, winW, winH};
    // Games can stop producing either scan buffer, including between menus.
    if (!tv || (layout == Layout::GamePad && pad)) return {{}, fit_picture(window, pad)};
    const auto full = fit_picture(window, tv);
    if (layout == Layout::PiP && pad) {
        const int border = std::max(2, full.h / 40);
        const int w = full.w / 3, h = full.h - 2 * border;
        auto inset = fit_picture({full.x + full.w - border - w, full.y + border, w, h, winW, winH}, pad, true);
        if (inset) return {full, inset};
    } else if (layout == Layout::Split && pad) {
        const int gap = std::max(2, winH / 90);
        const int w = (winW - gap) * 3 / 5;
        auto left = fit_picture({0, 0, w, winH, winW, winH}, tv);
        auto right = fit_picture({w + gap, 0, winW - gap - w, winH, winW, winH}, pad);
        if (left && right) return {left, right};
    }
    return {full, {}};
}
}  // namespace gfxdk
