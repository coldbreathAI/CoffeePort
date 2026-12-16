// SPDX-License-Identifier: MPL-2.0
// Render thread only. No changes to GX2's guest clock, flip queue or callbacks.
#pragma once
#include <chrono>
#include <cstdint>
#include <thread>
#ifdef __SWITCH2__
#include <switch.h>
#include "runtime.h"
#endif

namespace coffee_pacing {
constexpr unsigned rate(int index) {
    return index == 1 ? 30 : index == 2 ? 40 : index == 3 ? 60 : 0;
}

// Only used when there is no hardware cap. Keep a deadline instead of adding
// a fixed sleep to the cost of each frame. A late frame never incurs catch-up.
struct Limiter {
    using Clock = std::chrono::steady_clock;
    using Time = Clock::time_point;
    std::chrono::nanoseconds period{};
    Time next{};

    void reset(unsigned fps) {
        period = std::chrono::nanoseconds(fps ? (1'000'000'000u + fps - 1) / fps : 0);
        next = {};
    }

    Time deadline(Time now) {
        const Time target = next > now ? next : now;
        next = target + period;
        return target;
    }
};

struct State {
    uint64_t generation = 0;
    int cap = -1, sync = -1;
    unsigned interval = 1;
    Limiter fallback;
};
inline State state;

// Drako reads nwindowGetPresentInterval on each queued image. A later call to
// dkSwapchainSetSwapInterval would cancel the 120 Hz request. Reapply on a
// resize even if the allocator reused the old swapchain address.
inline unsigned configure(int cap, int sync, uint64_t generation) {
    auto& s = state;
    if (s.generation == generation && s.cap == cap && s.sync == sync) return s.interval;
    s = {};
    s.generation = generation;
    s.cap = cap;
    s.sync = sync;
    const unsigned fps = rate(cap);
    if (!fps && !sync) return 1; // the default uses the original swapchain path
    NWindow* window = nwindowGetDefault();
    uint16_t num = 0, den = 0;
    if (sync == 2) {
        // A zero interval is a request to the compositor, not a guarantee of
        // immediate scanout. Check admission before trusting the setting.
        if (R_SUCCEEDED(nwindowSetSwapInterval(window, 0)) &&
            R_SUCCEEDED(nwindowGetPresentInterval(window, &num, &den)) && !num) {
            s.fallback.reset(fps);
            LOG("[pacing] zero interval accepted, host limit %u", fps);
            return s.interval = 0;
        }
        LOG("[pacing] zero interval unavailable, using synchronized output");
    }
    // At 40 fps VI2 can request 120 Hz. A fixed 60 Hz display can still show
    // uneven holds. Never silently replace a user's target with a higher one.
    const unsigned target = fps ? fps : 60;
    const auto rc = nwindowSetFrameRates(window, target, target, sync != 1);
    if (R_SUCCEEDED(rc) && R_SUCCEEDED(nwindowGetPresentInterval(window, &num, &den)) &&
        num && den && unsigned(num) * target == den) {
        LOG("[pacing] target %u, interval %u/%u, VRR allowed %d", target,
            unsigned(num), unsigned(den), int(sync != 1));
        // Approximation for the legacy 60 Hz statistics only. VI2 controls
        // the actual presentation interval, including fractional divisors.
        return s.interval = target == 30 ? 2 : 1;
    }
    const auto restore = nwindowSetSwapInterval(window, 1);
    const auto vrr = nwindowSetVrr(window, sync != 1);
    s.fallback.reset(fps);
    LOG("[pacing] host limit %u, rate rc=0x%x, restore rc=0x%x, VRR rc=0x%x",
        fps, unsigned(rc), unsigned(restore), unsigned(vrr));
    return 1;
}

inline void pace() {
    auto& limiter = state.fallback;
    if (!limiter.period.count()) return;
    const auto now = Limiter::Clock::now();
    const auto deadline = limiter.deadline(now);
    if (deadline > now) std::this_thread::sleep_until(deadline);
}
} // namespace coffee_pacing
