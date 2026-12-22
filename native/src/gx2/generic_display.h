#pragma once
#ifdef NEXO_GENERIC
#include <atomic>
#include <array>
#include <cmath>
#include <cstdint>
#include <mutex>

namespace gx2::display {
inline thread_local uint32_t first_instance = 0;
inline std::atomic<uint32_t> main_core{UINT32_MAX};
// A timestamp can interrupt several times in one batch, including more than
// once at the same end of the pipe. Preserve FIFO order across both kinds.
// The renderer never waits for a guest callback. A stalled subscriber cannot
// grow memory indefinitely or block the render thread on a full queue.
class PipeEvents {
    std::mutex guard;
    std::array<uint8_t, 4096> entries{};
    std::atomic<unsigned> count{};
    unsigned head = 0;
public:
    static constexpr unsigned capacity = 4096;
    unsigned size() const { return count.load(std::memory_order_acquire); }
    bool push(unsigned type) {
        std::lock_guard lk(guard);
        const unsigned n = size();
        if (type > 1 || n == capacity) return false;
        entries[(head + n) % capacity] = uint8_t(type);
        count.store(n + 1, std::memory_order_release);
        return true;
    }
    bool pop(unsigned& type) {
        std::lock_guard lk(guard);
        const unsigned n = size();
        if (!n) return false;
        type = entries[head];
        head = (head + 1) % capacity;
        count.store(n - 1, std::memory_order_release);
        return true;
    }
    void clear() {
        std::lock_guard lk(guard);
        head = 0;
        count.store(0, std::memory_order_release);
    }
};
inline PipeEvents pending_pipe_events;
inline std::atomic<uint32_t> tv_aspect{1}, tv_resolution{4}, presentations{};
inline std::atomic<bool> tv_enabled{true}, drc_enabled{true};
inline std::atomic<float> tv_gamma{1.0f}, drc_gamma{1.0f};
inline bool set_gamma(bool pad, float gamma) {
    if (!std::isfinite(gamma) || gamma <= 0.0f) return false;
    (pad ? drc_gamma : tv_gamma).store(gamma, std::memory_order_relaxed);
    return true;
}
// Parameters can change on the guest core while the renderer is still
// draining the previous frame. Freeze them at submission, then publish only
// the outputs seen on the render thread after the swap has run.
struct FrameGamma {
    float tv, pad;
};
inline FrameGamma capture_gamma() {
    return {tv_gamma.load(std::memory_order_relaxed), drc_gamma.load(std::memory_order_relaxed)};
}
inline thread_local const FrameGamma* presenting = nullptr;
inline std::atomic<float> last_gamma[4]{};
inline std::atomic<uint32_t> scan_outputs{};
inline void mark_scan_output(uint32_t target) {
    if (target == 1 || target == 2 || target == 4 || target == 8)
        scan_outputs.fetch_or(target, std::memory_order_relaxed);
}
inline void reset_gamma() {
    tv_gamma = drc_gamma = 1.f;
    scan_outputs = 0;
    for (auto& value : last_gamma) value = 0;
}
struct Presentation {
    FrameGamma values;
    const FrameGamma* previous;
    explicit Presentation(FrameGamma gamma) : values(gamma), previous(presenting) {
        presenting = &values;
    }
    Presentation(const Presentation&) = delete;
    ~Presentation() { presenting = previous; }
    void commit() const {
        const uint32_t outputs = scan_outputs.exchange(0);
        for (unsigned i = 0; i < 4; ++i) {
            if (outputs & (1u << i)) last_gamma[i].store(i < 2 ? values.tv : values.pad);
        }
    }
};
inline float output_exponent(bool pad, float correction) {
    // The presentation shader applies pow(rgb, exponent) after sRGB encoding.
    if (presenting) return correction / (pad ? presenting->pad : presenting->tv);
    return correction / (pad ? drc_gamma : tv_gamma).load(std::memory_order_relaxed);
}
// The full 32-bit millisecond range fits in a steady_clock duration. Shutdown
// cancels waits without having to truncate the duration requested by the game.
constexpr uint32_t default_timeout_ms = 10000;
inline std::atomic<uint32_t> timeout_ms{default_timeout_ms};
inline std::atomic<bool> stopping{false};
inline uint32_t wait_budget_ms() {
    return timeout_ms.load(std::memory_order_relaxed);
}
// GX2MiscParam, in order: hang state, response, swap timeout and outstanding
// swaps. These guest settings never disable the native watchdog.
inline std::atomic<uint32_t> misc[4]{{0}, {1}, {1000}, {3}};
inline bool stop_waiting() {
    return stopping.load(std::memory_order_relaxed) ||
        (misc[0].load(std::memory_order_relaxed) && misc[1].load(std::memory_order_relaxed) != 1);
}
// Decaf's GX2SetMiscParam enables hang waits only for response 1.
// Diagnose an overdue, backlogged swap queue without resetting the host GPU.
inline void observe_backlog(uint64_t swaps, uint64_t oldest_ms) {
    if (!swaps || swaps < misc[3].load(std::memory_order_relaxed) ||
        oldest_ms < misc[2].load(std::memory_order_relaxed)) return;
    uint32_t clear = 0;
    misc[0].compare_exchange_strong(clear, 1, std::memory_order_relaxed);
}
inline void reset_wait_settings() {
    stopping = false;
    timeout_ms = default_timeout_ms;
    misc[0] = 0;
    misc[1] = 1;
    misc[2] = 1000;
    misc[3] = 3;
}
#ifdef __SWITCH__
void signal(uint64_t stamp);
uint64_t retired();
#endif
} // namespace gx2::display
#endif
