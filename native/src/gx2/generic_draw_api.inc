// SPDX-License-Identifier: MPL-2.0
// Consume events at guest synchronization points. Never enter guest code
// on the renderer thread or while holding the flip or callback lock.
namespace gx2::events {
struct Callback { uint32_t fn, context; };
static std::mutex lock;
static Callback callbacks[5]{};
static uint32_t drc_callback = 0;
static uint64_t last_flip = 0;
static thread_local bool delivering = false;
inline void reset() {
    std::lock_guard lk(lock);
    for (auto& cb : callbacks) cb = {};
    drc_callback = 0;
    last_flip = 0;
    display::pending_pipe_events.clear();
}
inline void deliver(Cpu* c, uint32_t type) {
    if (delivering || type >= 5) return;
    Callback cb;
    {
        std::lock_guard lk(lock);
        cb = callbacks[type];
    }
    if (!cb.fn || !dispatch::lookup(cb.fn)) return;
    struct Guard { ~Guard() { delivering = false; } } guard;
    delivering = true;
    guest_call(c, cb.fn, {type, cb.context});
}
inline void drain_stamps(Cpu* c) {
    auto& queue = display::pending_pipe_events;
    if (delivering || !queue.size()) return;
    static std::atomic_flag active = ATOMIC_FLAG_INIT;
    if (active.test_and_set(std::memory_order_acquire)) return;
    struct Guard { ~Guard() { active.clear(std::memory_order_release); } } guard;
    // Consume a snapshot. A callback can submit another interrupt, replace
    // itself or invoke a synchronization API on this same thread.
    unsigned type;
    for (unsigned left = queue.size(); left && queue.pop(type); --left) deliver(c, type);
}
struct Poll {
    Cpu* cpu;
    bool vsync;
    ~Poll() noexcept(false) {
        if (std::uncaught_exceptions()) return;
        drain_stamps(cpu);
        if (vsync) deliver(cpu, 2);
        const auto flips = flips_presented();
        {
            std::lock_guard lk(lock);
            if (flips == last_flip) return;
            last_flip = flips;
        }
        deliver(cpu, 3);
    }
};
}
HLE(gx2, GX2GetMainCoreId) { ret(c, gx2::display::main_core.load()); }
HLE(gx2, GX2GetSystemDRCScanMode) { ret(c, 1); } // One active GamePad.
HLE(gx2, GX2SetDRCConnectCallback) {
    const uint32_t slot = arg(c, 0), fn = arg(c, 1);
    if (slot > 1 || (fn && !dispatch::lookup(fn))) { ret(c, 0); return; }
    uint32_t old;
    {
        std::lock_guard lk(gx2::events::lock);
        old = gx2::events::drc_callback;
        gx2::events::drc_callback = fn;
    }
    if (fn && fn != old) guest_call(c, fn, {slot, 1});
    ret(c, old);
}
HLE(gx2, GX2SetEventCallback) {
    gx2::events::drain_stamps(c);
    const auto type = arg(c, 0), fn = arg(c, 1);
    if (type >= 5 || (fn && !dispatch::lookup(fn))) return;
    std::lock_guard lk(gx2::events::lock);
    gx2::events::callbacks[type] = {fn, arg(c, 2)};
    if (type == 3) gx2::events::last_flip = gx2::flips_presented();
}
HLE(gx2, GX2GetEventCallback) {
    if (arg(c, 0) >= 5) return;
    std::lock_guard lk(gx2::events::lock);
    const auto cb = gx2::events::callbacks[arg(c, 0)];
    if (gx2::resources::valid(arg(c, 1), 4)) st32(arg(c, 1), cb.fn);
    if (gx2::resources::valid(arg(c, 2), 4)) st32(arg(c, 2), cb.context);
}
HLE(gx2, GX2SetClearDepth) {
    const auto p = arg(c, 0);
    if (!(p & 3) && gx2::resources::valid(p, sizeof(GX2::GX2DepthBuffer)))
        reinterpret_cast<GX2::GX2DepthBuffer*>(mem::ptr(p))->clearDepth = farg(c, 0);
}
HLE(gx2, GX2SetClearStencil) {
    const auto p = arg(c, 0);
    if (!(p & 3) && gx2::resources::valid(p, sizeof(GX2::GX2DepthBuffer)))
        reinterpret_cast<GX2::GX2DepthBuffer*>(mem::ptr(p))->clearStencil = arg(c, 1) & 255;
}
HLE(gx2, GX2DrawEx2) {
    if (uint64_t(arg(c, 4)) + arg(c, 3) > (1ull << 32)) return;
    emit(OP_DRAW, {arg(c, 0), arg(c, 1), arg(c, 2), arg(c, 3), arg(c, 4)});
}
HLE(gx2, GX2DrawIndexedEx2) {
    if (uint64_t(arg(c, 6)) + arg(c, 5) > (1ull << 32)) return;
    emit(OP_DRAW_INDEXED, {arg(c, 0), arg(c, 1), arg(c, 2), arg(c, 3), arg(c, 4), arg(c, 5), arg(c, 6)});
}

// Unlike GX2CallDisplayList the source can be reused immediately. Copy the
// words before forwarding them, including when source and destination overlap.
HLE(gx2, GX2CopyDisplayList) {
    const auto src = arg(c, 0), size = arg(c, 1);
    if ((src & 3) || (size & 3) || size > (16u << 20) || !gx2::resources::valid(src, size)) return;
    std::vector<uint32_t> words(size / 4);
    std::memcpy(words.data(), mem::ptr(src), size);
    for (size_t i = 0; i < words.size();) {
        if ((words[i] & 255) >= OP_COUNT) {
            const auto context = packets::context(words.data() + i, uint32_t(words.size() - i));
            if (!context.count) return;
            words[i] = OP_SET_REGS | ((context.count + 1) << 8);
            words[i + 1] = context.first;
            packets::decode(&words[i + 2], &words[i + 2], context.count);
        }
        const auto h = words[i++];
        const auto n = h >> 8;
        if (n > words.size() - i) return;
        switch (Op(h & 255)) {
            case OP_NOP: break;
            case OP_SET_REGS: if (n < 2) return; break;
            case OP_SET_REG_PAIRS: if (n & 1) return; break;
            case OP_DRAW: if (n != 4 && n != 5) return; break;
            case OP_DRAW_INDEXED: if (n != 6 && n != 7) return; break;
            case OP_CLEAR_COLOR: if (n != kColorBufferWords + 4) return; break;
            case OP_CLEAR_DEPTH: if (n != kDepthBufferWords + 3) return; break;
            case OP_CLEAR_BUFFERS: if (n != kDepthBufferWords + kColorBufferWords + 7) return; break;
            case OP_COPY_SURFACE: if (n != kSurfaceWords * 2 + 4) return; break;
            case OP_COPY_TO_SCAN: if (n != kColorBufferWords + 1) return; break;
            case OP_INVALIDATE: if (n != 3) return; break;
            case OP_CONDITIONAL: if (n && n != 4) return; break;
            case OP_USER_STAMP: if (n != 5) return; break;
            case OP_DRAW_STREAM: if (n != 4) return; break;
            case OP_QUERY_MARK: if (n != 3) return; break;
            case OP_STREAM_CONTEXT: if (n != 3) return; break;
            case OP_DRAW_IMMEDIATE: if (n <= 5 || n - 5 > extra::max_inline / 4) return; break;
            case OP_SEMAPHORE: if (n != 2) return; break;
            default: return; // Host-only commands and unknown packet formats.
        }
        i += n;
    }
    for (size_t i = 0; i < words.size();) {
        const auto h = words[i++];
        emit(Op(h & 255), words.data() + i, h >> 8);
        i += h >> 8;
    }
}
