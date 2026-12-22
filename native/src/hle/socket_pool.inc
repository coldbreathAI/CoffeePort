// SPDX-License-Identifier: MPL-2.0
// Guest socket buffer registration. See WUT nn/nets2/somemopt.h.
// The local transport never opens a host socket or allocates a packet from
// the supplied region. Keep the owner asleep until the library is shut down.
#include <chrono>
#include <condition_variable>
#ifdef __SWITCH__
namespace hostui { bool closing_requested(); }
#endif
extern "C" void imp_coreinit_OSTestThreadCancel(Cpu*);
namespace socket_pool {
struct Session {
    std::mutex guard;
    std::condition_variable changed;
    uint64_t generation{}, cancellations{};
    uint32_t smallBytes{}, largeBytes{};
    bool initialized{}, multicast{};
    bool active() const { return smallBytes != 0; }
    void close() {
        ++generation;
        smallBytes = largeBytes = 0;
        initialized = multicast = false;
        changed.notify_all();
    }
};
static Session state;

// The interpreter can throw GuestExit on cancellation. Release only this
// generation, even if a different guest thread has already reopened it.
struct Lease {
    uint64_t generation;
    bool owner;
    ~Lease() {
        if (!owner) return;
        std::lock_guard hold(state.guard);
        if (generation == state.generation) state.close();
    }
};

static uint32_t request(Cpu* c) {
    const auto op = arg(c,0), buffer = arg(c,1), size = arg(c,2), flags = arg(c,3);
    const bool owner = op == 1;
    Lease lease{0, false};
    uint64_t cancels;
    {
        std::lock_guard hold(state.guard);
        if (op == 2) return state.active() ? 0u : failed;
        if (op == 4) {
            ++state.cancellations;
            state.changed.notify_all();
            return 0;
        }
        if (owner) {
            if (state.active() || (buffer & 63) || (flags & ~1u) ||
                size < 0x20000 || size > 0x300000 || !writable_buffer(buffer, size))
                return failed;
            state.largeBytes = (size / (flags ? 2 : 5)) & ~63u;
            state.smallBytes = size - state.largeBytes;
            state.changed.notify_all();
            lease.owner = true;
        } else if (op != 3) return failed;
        else if (state.active()) return 0;
        lease.generation = state.generation;
        cancels = state.cancellations;
    }
    const auto ready = [&] {
        return state.generation != lease.generation ||
            (!owner && (state.cancellations != cancels || state.active()));
    };
    for (;;) {
        // Tests for thread cancellation, emulator shutdown and both scheduler
        // transitions must happen outside the session lock.
        imp_coreinit_OSTestThreadCancel(c);
#ifdef __SWITCH__
        if (hostui::closing_requested()) return owner ? 0 : failed;
#endif
        BlockingScope sleep;
        std::unique_lock hold(state.guard);
        if (!state.changed.wait_for(hold, std::chrono::milliseconds(20), ready)) continue;
        if (owner) return 0;
        return state.generation == lease.generation && state.cancellations == cancels ? 0 : failed;
    }
}
} // namespace socket_pool
HLE(nn_nets2, somemopt) { ret(c, socket_pool::request(c)); }
HLE(nsysnet, socket_lib_init) {
    std::lock_guard hold(socket_pool::state.guard);
    socket_pool::state.initialized = true;
    ret(c,0);
}
HLE(nsysnet, socket_lib_finish) {
    std::lock_guard hold(socket_pool::state.guard);
    socket_pool::state.close();
    ret(c,0);
}
HLE(nsysnet, set_multicast_state) {
    std::lock_guard hold(socket_pool::state.guard);
    if (!socket_pool::state.initialized) { no_socket(c); return; }
    socket_pool::state.multicast = arg(c,0) != 0;
    ret(c,0);
}
