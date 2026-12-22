// SPDX-License-Identifier: MPL-2.0
// Local controls for the single-screen port. Normalized positions use a top-left origin.
#pragma once
#include "input.h"
#include <algorithm>
#include <cmath>

namespace nexo_pad {
// An exact-match profile may install these before any guest threads start.
// The common runtime has no knowledge of a title's addresses or memory layout.
inline void (*ownership)(bool) = nullptr;
inline void (*sample_motion)(uint32_t, float, float) = nullptr;
inline void player_one(bool gamepad) { if (ownership) ownership(gamepad); }
inline void deadzone(float& x, float& y, float threshold) {
    const float r = std::sqrt(x*x + y*y);
    if (!(r > threshold)) { x = y = 0; return; }
    const float scale = std::min(1.0f, (r - threshold)/(1.0f - threshold))/r;
    x *= scale;
    y *= scale;
}

// Keep the stick directions in the VPAD high bits. A simultaneous digital D-pad
// direction would make the original game classify analog movement as digital.
inline uint32_t directions(const input::PadState& p, uint32_t previous) {
    uint32_t hold = p.buttons;
    auto axis = [&](float v, uint32_t negative, uint32_t positive) {
        const uint32_t bit = v < 0 ? negative : positive;
        if (std::abs(v) >= ((previous & bit) ? .22f : .50f)) hold |= bit;
    };
    axis(p.lx, 0x40000000u, 0x20000000u);
    axis(p.ly, 0x08000000u, 0x10000000u);
#ifdef NEXO_GENERIC
    axis(p.rx, 0x04000000u, 0x02000000u);
    axis(p.ry, 0x00800000u, 0x01000000u);
#endif
    return hold;
}

// Wii U has one stylus. Do not turn a finger that started over the TV, a
// second finger, or a held finger through a layout change into a new tap.
struct Contact {
    uint32_t id = 0;
    bool down = false, blocked = false;
    void cancel() { blocked = true; }
    void release() { down = blocked = false; }
    bool accept(uint32_t finger, bool inside) {
        if (!down) { id = finger; down = true; }
        if (id != finger || !inside) blocked = true;
        return !blocked;
    }
};

// The DRC cursor belongs to the host. A physical touch always wins. The two
// stick clicks used to swap screens cannot place a block during the transition.
struct Screen {
    bool latched = false;
    bool pressed = false;
    bool holding = false;
    bool visible = false;
    float x = .5f, y = .5f;
    uint64_t since = 0, last = 0, visible_until = 0;

    bool switch_pressed(uint32_t buttons) {
        const uint32_t click = buttons & (input::kStickL | input::kStickR);
        if (!click) latched = false;
        if (latched || click != (input::kStickL | input::kStickR)) return false;
        latched = true;
        pressed = holding = visible = false;
        visible_until = 0;
        return true;
    }

    void update(input::PadState& p, bool drc, bool ready, uint64_t now, bool passStick = false) {
        const float dt = last ? std::min(float(now - last) * 1e-9f, .05f) : 1.0f / 60.0f;
        last = now;
        const bool right = p.buttons & input::kStickR;
#ifdef NEXO_GENERIC
        if (latched || (drc && !passStick))
#endif
            p.buttons &= ~(input::kStickL | input::kStickR);
        if (latched || !drc || !ready || p.touch || passStick) {
            if (p.touch && drc && ready && !latched) { x = p.tx; y = p.ty; }
            else p.touch = false;
            if (drc && (!passStick || latched)) p.rx = p.ry = 0;
            pressed = holding = visible = false;
            visible_until = 0;
            return;
        }
        const float speed = (.28f + .82f * std::hypot(p.rx, p.ry)) * dt;
        x = std::clamp(x + p.rx * speed, 0.f, 1.f);
        y = std::clamp(y - p.ry * speed * (16.f/9.f), 0.f, 1.f);
        if (p.rx || p.ry || right || pressed) visible_until = now + 2200000000ull;
        visible = now < visible_until;
        p.rx = p.ry = 0;
        if (right && !pressed) since = now;
        if (right && now - since >= 85000000ull) holding = true;
        // A short click becomes one touch on release. Long clicks are drags.
        p.touch = right ? holding : (pressed && !holding);
        if (!right) holding = false;
        pressed = right;
        p.tx = x;
        p.ty = y;
    }
};

// The host and the game can tick at different rates. Keep a jump/tap pressed
// at least until the next sample, even if a frame was missed during a load.
struct Sample {
    input::PadState now{};
    uint32_t queued_buttons = 0;
    bool queued_touch = false;
    float tx = 0, ty = 0;
    void push(const input::PadState& p) {
        constexpr uint32_t latch = input::kA | input::kB | input::kX | input::kY |
            input::kL | input::kR | input::kZL | input::kZR | input::kPlus | input::kMinus;
        queued_buttons |= (p.buttons & ~now.buttons) & latch;
        if (p.touch) { queued_touch = true; tx = p.tx; ty = p.ty; }
        now = p;
    }
    input::PadState consume() {
        auto p = now;
        p.buttons |= queued_buttons;
        queued_buttons = 0;
        if (queued_touch) { p.touch = true; p.tx = tx; p.ty = ty; queued_touch = false; }
        return p;
    }
};

inline uint16_t calibrated(int raw, int range, int pixels) {
    return uint16_t(std::clamp((raw * pixels + range / 2) / range, 0, pixels - 1));
}

// Static pose from the right stick. Same GamePad axes as NSMBU-Recomp's
// input/motion/fusion.cpp (d35573d), with centered sticks lying flat.
struct Tilt {
    float ax, ay, az;
    float roll, pitch;
    float basis[3][3];
    Tilt(float x, float y) {
        constexpr float range = 1.3962634016f; // 80 degrees
        const float a = -x * range, b = y * range;
        const float sa = std::sin(a), ca = std::cos(a), sb = std::sin(b), cb = std::cos(b);
        ax = -sa*cb; ay = -sb; az = ca*cb;
        roll = -a / 6.283185307f;
        pitch = -b / 6.283185307f;
        basis[0][0]=ca; basis[0][1]=sa*cb; basis[0][2]=-sa*sb;
        basis[1][0]=-sa; basis[1][1]=ca*cb; basis[1][2]=-ca*sb;
        basis[2][0]=0; basis[2][1]=sb; basis[2][2]=cb;
    }
};
}
