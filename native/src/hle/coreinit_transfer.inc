// Process-local transfer data and alternating TV/DRC texture descriptors.
// Only the small descriptor is copied. Its image addresses stay in PPC memory.
namespace cafe_transfer {
static std::mutex gate;
constexpr uint32_t capacity = 0x10000;
static uint32_t bytes;
static uint32_t data() {
    static const auto p = mem::runtime_alloc(capacity, 64);
    return p;
}
bool append_sysargs(const uint8_t* src, uint32_t n) {
    std::lock_guard<std::mutex> hold(gate);
    if (!src || n > capacity - bytes) return false;
    memmove(mem::ptr(data() + bytes), src, n);
    bytes += n;
    return true;
}
struct Display {
    unsigned active = 1;
    bool valid[2]{}, gamma_set[2]{};
    double gamma[2]{};
    uint32_t storage = 0;
    unsigned next() const { return active ^ 1; }
    uint32_t slot(unsigned i) {
        if (!storage) {
            storage = mem::runtime_alloc(0x200, 64);
            memset(mem::ptr(storage), 0, 0x200);
        }
        return i > 1 ? 0 : storage + i * 0x100;
    }
};
static Display tv, drc;
static Display* screen(uint32_t s) { return s == 2 ? &tv : s == 4 ? &drc : nullptr; }
static uint32_t mask(unsigned i) {
    return (tv.valid[i == 2 ? tv.active : i] ? 2 : 0) |
           (drc.valid[i == 2 ? drc.active : i] ? 4 : 0);
}
static void read(Cpu* c, unsigned i) {
    const auto out = arg(c, 1), n = arg(c, 2);
    auto* s = screen(arg(c, 0));
    if (!s || n > 0x100 || !cafe_sync::mapped(out, n)) return;
    std::lock_guard<std::mutex> hold(gate);
    if (i == 2) i = s->active;
    if (s->valid[i]) memmove(mem::ptr(out), mem::ptr(s->slot(i)), n);
    else memset(mem::ptr(out), 0, n);
}
static void gamma(Cpu* c, unsigned i) {
    auto* s = screen(arg(c, 0));
    std::lock_guard<std::mutex> hold(gate);
    if (!s || !s->gamma_set[i] || !cafe_sync::mapped(arg(c, 1), 4)) { ret(c, 0); return; }
    stf32(arg(c, 1), s->gamma[i]);
    ret(c, 1);
}
static void pointer(Cpu* c, bool write) {
    auto* s = screen(arg(c, 0));
    std::lock_guard<std::mutex> hold(gate);
    ret(c, s ? s->slot(write ? s->next() : s->active) : 0);
}
static void clear(Display& s, unsigned i) {
    s.valid[i] = s.gamma_set[i] = false;
    if (s.storage) memset(mem::ptr(s.slot(i)), 0, 0x100);
    if (s.active == i && s.valid[s.next()]) s.active = s.next();
}
static std::atomic<uint32_t> recovery{0};
}
HLE(coreinit, __OSSetCrashRecovery) { cafe_transfer::recovery.store(arg(c, 0)); }
HLE(coreinit, __OSGetCrashRecovery) { ret(c, cafe_transfer::recovery.load()); }
HLE(coreinit, __OSGetCopyDataPtr) { ret(c, cafe_transfer::data()); }
// The foreground application's clipboard is private to this process. It
// contains opaque bytes and never communicates with a host clipboard.
namespace cafe_clipboard {
static std::mutex gate;
static uint8_t bytes[0x800];
static uint32_t used;
}
HLE(coreinit, OSCopyToClipboard) {
    using namespace cafe_clipboard;
    const auto p = arg(c, 0), n = arg(c, 1);
    if (n > sizeof(bytes) || (n && !cafe_sync::mapped(p, n))) { ret(c, 0); return; }
    std::lock_guard<std::mutex> hold(gate);
    if (n) memcpy(bytes, mem::ptr(p), n);
    if (n < used) memset(bytes + n, 0, used - n);
    used = n;
    ret(c, 1);
}
HLE(coreinit, OSCopyFromClipboard) {
    using namespace cafe_clipboard;
    const auto p = arg(c, 0), out = arg(c, 1);
    if (!cafe_sync::mapped(out, 4)) { ret(c, 0); return; }
    std::lock_guard<std::mutex> hold(gate);
    const auto capacity = ld32(out), n = std::min(capacity, used);
    if (p && (!capacity || !cafe_sync::mapped(p, n))) { ret(c, 0); return; }
    if (p && n) memcpy(mem::ptr(p), bytes, n);
    st32(out, used);
    ret(c, 1);
}
HLE(coreinit, __OSGetCopyDataSize) {
    std::lock_guard<std::mutex> hold(cafe_transfer::gate);
    ret(c, cafe_transfer::bytes);
}
HLE(coreinit, __OSClearCopyData) {
    using namespace cafe_transfer;
    std::lock_guard<std::mutex> hold(gate);
    if (bytes) memset(mem::ptr(data()), 0, bytes);
    bytes = 0;
}
HLE(coreinit, __OSResizeCopyData) {
    using namespace cafe_transfer;
    const auto n = arg(c, 0);
    if (n > capacity) { ret(c, 0); return; }
    std::lock_guard<std::mutex> hold(gate);
    if (n > bytes) memset(mem::ptr(data() + bytes), 0, n - bytes);
    if (n < bytes) memset(mem::ptr(data() + n), 0, bytes - n);
    bytes = n;
    ret(c, 1);
}
HLE(coreinit, __OSAppendCopyData) {
    const auto src = arg(c, 0), n = arg(c, 1);
    ret(c, cafe_sync::mapped(src, n) && cafe_transfer::append_sysargs(mem::ptr(src), n));
}
HLE(coreinit, __OSSetSavedFrame) {
    const auto src = arg(c, 1), n = arg(c, 2);
    auto* s = cafe_transfer::screen(arg(c, 0));
    if (!s || !n || n > 0x100 || !cafe_sync::mapped(src, n)) { ret(c, UINT32_MAX); return; }
    std::lock_guard<std::mutex> hold(cafe_transfer::gate);
    const auto slot = s->next(), p = s->slot(slot);
    memmove(mem::ptr(p), mem::ptr(src), n);
    memset(mem::ptr(p + n), 0, 0x100 - n);
    s->active = slot;
    s->valid[slot] = true;
    s->gamma_set[slot] = false;
    ret(c, 0);
}
HLE(coreinit, __OSGetSavedFrame) { cafe_transfer::read(c, 2); }
HLE(coreinit, __OSGetSavedFrameA) { cafe_transfer::read(c, 0); }
HLE(coreinit, __OSGetSavedFrameB) { cafe_transfer::read(c, 1); }
HLE(coreinit, __OSGetSavedFramePtr) {
    auto* s = cafe_transfer::screen(arg(c, 1));
    std::lock_guard<std::mutex> hold(cafe_transfer::gate);
    ret(c, s && arg(c, 0) < 2 ? s->slot(arg(c, 0)) : 0);
}
HLE(coreinit, __OSGetSavedFramePtrForRead) { cafe_transfer::pointer(c, false); }
HLE(coreinit, __OSGetSavedFramePtrForWrite) { cafe_transfer::pointer(c, true); }
HLE(coreinit, __OSGetSavedFrames) {
    std::lock_guard<std::mutex> hold(cafe_transfer::gate);
    ret(c, cafe_transfer::mask(2));
}
HLE(coreinit, __OSGetSavedFramesA) {
    std::lock_guard<std::mutex> hold(cafe_transfer::gate);
    ret(c, cafe_transfer::mask(0));
}
HLE(coreinit, __OSGetSavedFramesB) {
    std::lock_guard<std::mutex> hold(cafe_transfer::gate);
    ret(c, cafe_transfer::mask(1));
}
HLE(coreinit, __OSSetSavedFrameGamma) {
    auto* s = cafe_transfer::screen(arg(c, 0));
    if (!s) return;
    std::lock_guard<std::mutex> hold(cafe_transfer::gate);
    s->gamma[s->active] = c->f[1].ps0;
    s->gamma_set[s->active] = true;
}
HLE(coreinit, __OSGetSavedFrameGammaA) { cafe_transfer::gamma(c, 0); }
HLE(coreinit, __OSGetSavedFrameGammaB) { cafe_transfer::gamma(c, 1); }
HLE(coreinit, __OSClearSavedFrame) {
    const auto i = arg(c, 0);
    auto* s = cafe_transfer::screen(arg(c, 1));
    if (!s || i > 1) { ret(c, 0); return; }
    std::lock_guard<std::mutex> hold(cafe_transfer::gate);
    cafe_transfer::clear(*s, i);
    ret(c, cafe_transfer::mask(i));
}
HLE(coreinit, __OSResetSavedFrame) {
    auto* s = cafe_transfer::screen(arg(c, 0));
    if (!s) return;
    std::lock_guard<std::mutex> hold(cafe_transfer::gate);
    cafe_transfer::clear(*s, 0);
    cafe_transfer::clear(*s, 1);
    s->active = 1;
}
