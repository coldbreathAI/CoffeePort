// SPDX-License-Identifier: MPL-2.0
// Guest-only debug capture notifications. WUT gx2/debug.h defines the v1
// callback table and frame timing. Decaf gx2_debugcapture.cpp documents
// allocator and memory events. Native render commands are never offered to
// a PM4 consumer. No filename is opened, interpreted or logged on the host.
namespace gx2::capture {
enum Field : unsigned {
    Shutdown = 1, Allocators, Start, End, Enabled, Alloc, Free, Invalidate, Surface, Swap, Submit
};
struct Client { uint32_t fn[12]{}; };
struct Pending {
    uint32_t frames = 0;
    char label[256]{};
};
static Client client;
static Pending pending;
static std::mutex guard;
static std::atomic_bool installed{false};
static std::atomic_flag active = ATOMIC_FLAG_INIT;

// A callback can re-enter GX2, including from the guest's allocator. Never
// hold a mutex across a call to the guest or share writable surface scratch
// with an overlapping swap. Capture is optional and cannot stall rendering.
struct Session {
    bool owner;
    Session() : owner(!active.test_and_set(std::memory_order_acquire)) {}
    ~Session() { if (owner) active.clear(std::memory_order_release); }
    Session(const Session&) = delete;
};
static Client snapshot() {
    std::lock_guard lk(guard);
    return client;
}
static uint32_t invoke(Cpu* c, const Client& cb, Field f, std::initializer_list<uint32_t> args = {}) {
    const auto fn = cb.fn[f];
    return fn && dispatch::lookup(fn) ? guest_call(c, fn, args) : 0;
}
static bool install(Cpu* c, uint32_t ptr) {
    if ((ptr & 3) || !resources::guest_range(ptr, 48) || ld32(ptr) != 1) return false;
    Session access;
    if (!access.owner) return false;
    Client incoming{};
    for (unsigned i = Shutdown; i <= Submit; ++i) {
        const auto fn = ld32(ptr + i * 4);
        if (!fn || !dispatch::lookup(fn)) return false;
        incoming.fn[i] = fn;
    }
    buffers::Allocator defaults;
    {
        std::lock_guard lk(buffers::mutex);
        defaults = buffers::default_allocator;
    }
    {
        std::lock_guard lk(guard);
        client = incoming;
        pending = {};
        installed.store(true, std::memory_order_release);
    }
    invoke(c, incoming, Allocators, {defaults.alloc, defaults.release});
    return true;
}
static void notify(Cpu* c, Field field, uint32_t address, uint32_t size = 1, uint32_t alignment = 0) {
    if (!installed.load(std::memory_order_acquire) || !resources::guest_range(address, size)) return;
    Session access;
    if (!access.owner) return;
    const auto cb = snapshot();
    if (!invoke(c, cb, Enabled)) return;
    if (field == Alloc) invoke(c, cb, Alloc, {address, size, alignment});
    if (field == Free) invoke(c, cb, Free, {address});
    if (field == Invalidate) invoke(c, cb, Invalidate, {address, size});
}
static void schedule(uint32_t label, uint32_t frames) {
    if (!installed.load(std::memory_order_acquire)) return;
    Pending request{};
    request.frames = frames;
    if (frames && label) {
        for (uint32_t i = 0; i + 1 < sizeof request.label; ++i) {
            if (!resources::guest_range(label, i + 1)) return;
            request.label[i] = char(*mem::ptr(label + i));
            if (!request.label[i]) break;
        }
    }
    std::lock_guard lk(guard);
    pending = request;
}
static uint32_t surface() {
    GX2::GX2ColorBuffer tv{};
    if (!scan::current(1, tv)) return 0;
    static const auto ptr = mem::runtime_alloc(sizeof tv.surface, 64);
    if (ptr) std::memcpy(mem::ptr(ptr), &tv.surface, sizeof tv.surface);
    return ptr;
}
static void begin(Cpu* c, const Client& cb, uint32_t label, bool synchronize) {
    if (synchronize) capture_draw_done(c);
    invoke(c, cb, Start, {label});
    invoke(c, cb, Surface, {surface()});
}
static void finish(Cpu* c, const Client& cb, bool synchronize) {
    if (synchronize) capture_flush(c);
    invoke(c, cb, End);
}
static void immediate(Cpu* c, bool start) {
    if (!installed.load(std::memory_order_acquire)) return;
    Session access;
    if (!access.owner) return;
    const auto cb = snapshot();
    if (start) {
        const auto label = arg(c, 0);
        if (!label || resources::guest_range(label, 1)) begin(c, cb, label, !(arg(c, 1) & 1));
    } else finish(c, cb, !(arg(c, 0) & 1));
}
static void swap(Cpu* c) {
    if (!installed.load(std::memory_order_acquire)) return;
    Session access;
    if (!access.owner) return;
    const auto cb = snapshot();
    const bool enabled = invoke(c, cb, Enabled) != 0;
    Pending request;
    {
        std::lock_guard lk(guard);
        request = pending;
        if (enabled && pending.frames) --pending.frames;
    }
    if (enabled) {
        capture_draw_done(c);
        invoke(c, cb, Swap, {surface()});
        if (request.frames == 1) finish(c, cb, true);
    } else if (request.frames) {
        static const uint32_t label = mem::runtime_alloc(sizeof request.label, 16);
        if (!label) return;
        std::memcpy(mem::ptr(label), request.label, sizeof request.label);
        begin(c, cb, label, true);
    }
}
static void reset(Cpu* c) {
    if (!installed.exchange(false)) return;
    Client old;
    {
        std::lock_guard lk(guard);
        old = client;
        client = {};
        pending = {};
    }
    Session access;
    if (access.owner) invoke(c, old, Shutdown);
}
} // namespace gx2::capture

HLE(gx2, _GX2DebugSetCaptureInterface) { ret(c, gx2::capture::install(c, arg(c, 0))); }
HLE(gx2, GX2DebugCaptureFrame) { gx2::capture::schedule(arg(c, 0), 1); }
HLE(gx2, GX2DebugCaptureFrames) { gx2::capture::schedule(arg(c, 0), arg(c, 1)); }
HLE(gx2, GX2NotifyMemAlloc) {
    gx2::capture::notify(c, gx2::capture::Alloc, arg(c, 0), arg(c, 1), arg(c, 2));
}
HLE(gx2, GX2NotifyMemFree) { gx2::capture::notify(c, gx2::capture::Free, arg(c, 0)); }
