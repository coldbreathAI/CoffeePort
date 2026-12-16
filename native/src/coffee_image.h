// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <array>
#include <cstdint>

namespace coffee_image {

// Profile values are optional. Zero preserves the existing renderer settings.
// Only the render thread reads or updates this table. It is not part of Surface:
// several prebuilt renderer objects share that type's binary layout.
struct ShadowUsage {
    const void* owner{};
    bool drawn{}, compared{}, excluded{}, active{};
    uint32_t bytes{};
};
struct ShadowPolicy {
    bool enabled{};
    std::array<ShadowUsage, 64> seen{};
    static constexpr uint32_t budget = 32u << 20;

    template<class Surface>
    bool candidate(const Surface* s) const {
        return enabled && s && s->isDepth && s->renderTarget && s->mips == 1 && s->slices == 1 &&
               (s->format == 5 || s->format == 0x80e) && s->width == s->height &&
               (s->width == 256 || s->width == 512 || s->width == 1024);
    }

    ShadowUsage* find(const void* s) {
        for (auto& e : seen)
            if (e.owner == s) return &e;
        return nullptr;
    }
    ShadowUsage* observe(const void* s) {
        if (auto* e = find(s)) return e;
        if (auto* e = find(nullptr)) { e->owner = s; return e; }
        return nullptr; // leave additional buffers at native size
    }
    void forget(const void* s) {
        if (enabled)
            if (auto* e = find(s)) *e = {};
    }
    template<class Surface>
    void draw(const Surface* s, bool withColor) {
        if (!candidate(s)) return;
        if (auto* e = observe(s)) {
            e->drawn = true;
            e->excluded |= withColor;
        }
    }
    template<class Surface>
    void sample(const Surface* s, bool compare) {
        if (!candidate(s)) return;
        if (auto* e = observe(s)) {
            e->compared |= compare;
            e->excluded |= !compare;
        }
    }
    // A square Z buffer alone is insufficient evidence. Only change size when
    // all previous contents are being discarded. Keep the original allocation
    // for an immediate return to native size if a later pass uses color too.
    template<class Surface>
    bool on_full_clear(const Surface* s, float scale) {
        if (!candidate(s) || (scale != 0.5f && scale != 2.f)) return false;
        auto* e = find(s);
        if (!e || e->active || e->excluded || !e->drawn || !e->compared) return false;
        const uint32_t side = scale > 1.f ? s->width * 2 : s->width / 2;
        const uint32_t bytes = side * side * (s->format == 5 ? 2 : 4);
        uint32_t used = 0;
        for (const auto& entry : seen) used += entry.bytes;
        if (bytes > budget - used) return false;
        e->bytes = bytes;
        e->active = true;
        return true;
    }
    void failed(const void* s) {
        if (auto* e = find(s)) {
            e->active = false;
            e->excluded = true;
            e->bytes = 0;
        }
    }
    bool active(const void* s) {
        const auto* e = find(s);
        return e && e->active && !e->excluded;
    }
};
inline ShadowPolicy shadows;

inline void apply(int filtering, int quality, int fxaa, void (*set_filter)(int),
                  void (*set_shadows)(float), void (*set_fxaa)(bool)) {
    if (filtering >= 1 && filtering <= 4) set_filter(1 << filtering);
    shadows = {};
    shadows.enabled = quality == 1 || quality == 2;
    if (shadows.enabled) set_shadows(quality == 1 ? 0.5f : 2.f);
    if (fxaa == 1 || fxaa == 2) set_fxaa(fxaa == 1);
}
} // namespace coffee_image
