#pragma once
#ifdef NEXO_GENERIC
#include <atomic>
#include <cmath>
#include <cstdint>

namespace gx2::display {
inline std::atomic<float> tv_gamma{1.0f}, drc_gamma{1.0f};
inline bool set_gamma(bool pad, float gamma) {
    if (!std::isfinite(gamma) || gamma <= 0.0f) return false;
    (pad ? drc_gamma : tv_gamma).store(gamma, std::memory_order_relaxed);
    return true;
}
inline float output_exponent(bool pad, float correction) {
    // The presentation shader applies pow(rgb, exponent) after sRGB encoding.
    return correction / (pad ? drc_gamma : tv_gamma).load(std::memory_order_relaxed);
}
constexpr uint32_t timeout_ms = 10000;
#ifdef __SWITCH__
void signal(uint64_t stamp);
uint64_t retired();
#endif
} // namespace gx2::display
#endif
