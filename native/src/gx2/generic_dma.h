#pragma once
#ifdef NEXO_GENERIC
#include "generic_display.h"
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <mutex>
#include <vector>

namespace gx2::dma {
// DMAE and GX2 are separate FIFOs. A guest may submit a GX2 WAIT, issue
// several DMA copies on that same CPU, and only then submit the DMA SIGNAL.
// Execute ready DMA transfers inline, keeping blocked work in submission
// order until the other engine signals. Never wait on GX2 in a DMA submit.
enum class Kind { Copy, Fill, Wait, Signal };
struct Command {
    Kind kind;
    uint32_t dst, src_or_value = 0, bytes = 0, swap = 0;
    uint64_t stamp = 0;
};

inline bool semaphore_valid(uint32_t addr, uint32_t action) {
    return action <= 1 && !(addr & 7) && resources::valid(addr, 8);
}

class Queue {
    std::mutex mutex;
    std::condition_variable changed;
    std::deque<Command> pending;
    std::vector<resources::Range> dirty;
    bool flush_queued = false;
    uint64_t last = 0, completed = 0;

    // Both devices use a little-endian 64-bit counter in guest memory,
    // unlike CPU integers. A wait consumes exactly one available signal.
    static bool take(uint32_t addr) {
        auto* p = reinterpret_cast<uint64_t*>(mem::ptr(addr));
        uint64_t count = __atomic_load_n(p, __ATOMIC_ACQUIRE);
        while (count && !__atomic_compare_exchange_n(p, &count, count - 1, false,
                                                    __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {}
        return count != 0;
    }
    static void signal(uint32_t addr) {
        __atomic_fetch_add(reinterpret_cast<uint64_t*>(mem::ptr(addr)), 1, __ATOMIC_RELEASE);
    }

    void transfer(const Command& cmd) {
        if (!cmd.bytes) return;
        auto* dst = mem::ptr(cmd.dst);
        if (cmd.kind == Kind::Fill) {
            const uint32_t value = __builtin_bswap32(cmd.src_or_value);
            for (uint32_t i = 0; i < cmd.bytes; i += 4) memcpy(dst + i, &value, 4);
        } else {
            // Texture relocation can overlap in either direction.
            memmove(dst, mem::ptr(cmd.src_or_value), cmd.bytes);
            if (cmd.swap) {
                const uint32_t group = 1u << cmd.swap;
                for (uint32_t i = 0; i < cmd.bytes; i += group)
                    std::reverse(dst + i, dst + i + group);
            }
        }
        // Merge adjacent chunks, including backwards copies. Keep disjoint
        // writes separate to avoid discarding unrelated GPU surfaces.
        if (!dirty.empty()) {
            auto& prev = dirty.back();
            if (prev.addr + prev.size >= cmd.dst && cmd.dst + cmd.bytes >= prev.addr) {
                const uint32_t end = std::max(prev.addr + prev.size, cmd.dst + cmd.bytes);
                prev.addr = std::min(prev.addr, cmd.dst);
                prev.size = end - prev.addr;
                return;
            }
        }
        dirty.push_back({cmd.dst, cmd.bytes});
    }

    void drain() {
        const auto before = completed;
        while (!pending.empty()) {
            const auto& cmd = pending.front();
            if (cmd.kind == Kind::Wait) {
                if (!take(cmd.dst)) break;
            } else if (cmd.kind == Kind::Signal) signal(cmd.dst);
            else transfer(cmd);
            completed = cmd.stamp;
            pending.pop_front();
        }
        if (before != completed) changed.notify_all();
    }

    template <class Ready>
    bool wait(std::unique_lock<std::mutex>& lock, uint32_t timeout_ms, Ready ready, bool gpu = false) {
        using namespace std::chrono;
        const auto deadline = steady_clock::now() + milliseconds(timeout_ms);
        for (;;) {
            drain();
            if (ready()) return true;
            const auto now = steady_clock::now();
            if (now >= deadline || (gpu && display::stop_waiting())) return false;
            // A direct CPU memory write won't notify this condition variable.
            changed.wait_until(lock, std::min(deadline, now + milliseconds(1)));
        }
    }

public:
    uint64_t submit(Command cmd, uint64_t now) {
        std::lock_guard<std::mutex> lock(mutex);
        if (pending.size() >= 65536) {
            drain();
            if (pending.size() >= 65536) return 0;
        }
        cmd.stamp = last = std::max(last + 1, now);
        pending.push_back(cmd);
        drain();
        return last;
    }
    uint64_t submitted() {
        std::lock_guard<std::mutex> lock(mutex);
        return last;
    }
    uint64_t retired() {
        std::lock_guard<std::mutex> lock(mutex);
        drain();
        return completed;
    }
    bool wait_done(uint64_t stamp, uint32_t timeout_ms) {
        std::unique_lock<std::mutex> lock(mutex);
        return stamp <= last && wait(lock, timeout_ms, [&] { return completed >= stamp; });
    }
    bool gpu_wait(uint32_t addr, uint32_t timeout_ms) {
        std::unique_lock<std::mutex> lock(mutex);
        return wait(lock, timeout_ms, [&] { return take(addr); }, true);
    }
    void gpu_signal(uint32_t addr) {
        std::lock_guard<std::mutex> lock(mutex);
        signal(addr);
        drain();
    }
    bool request_flush() {
        std::lock_guard<std::mutex> lock(mutex);
        if (flush_queued || dirty.empty()) return false;
        return flush_queued = true;
    }
    std::vector<resources::Range> take_dirty() {
        std::vector<resources::Range> writes;
        std::lock_guard<std::mutex> lock(mutex);
        writes.swap(dirty);
        flush_queued = false;
        return writes;
    }
};

inline Queue& queue() {
    static Queue q;
    return q;
}
} // namespace gx2::dma
#endif
