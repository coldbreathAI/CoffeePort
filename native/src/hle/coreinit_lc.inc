// SPDX-License-Identifier: MPL-2.0
// Locked cache is separate from the heap. Each emulated core has its own
// address range and nested DMA users. DMA copies complete synchronously.
namespace cafe_lc {
constexpr uint32_t capacity = 0x4000;
constexpr uint32_t unit = 512;
constexpr uint32_t blocks = capacity / unit;
struct Window {
    std::mutex lock;
    uint8_t reserved[blocks]{};
    uint32_t dmaUsers = 0;
};
static Window cache[3];
static unsigned core() {
    const unsigned i = unsigned(threads::current_core());
    return i < 3 ? i : 1;
}
static constexpr uint32_t base(unsigned i) { return 0xFFC00000u + i * 0x40000u; }
static uint32_t allocate(unsigned i, uint32_t size) {
    if (!size || size > capacity) return 0;
    auto& w = cache[i];
    std::lock_guard<std::mutex> guard(w.lock);
    const unsigned need = (size + unit - 1) / unit;
    unsigned empty = 0;
    for (unsigned j = 0; j < blocks; ++j) {
        empty = w.reserved[j] ? 0 : empty + 1;
        if (empty < need) continue;
        const unsigned start = j + 1 - need;
        std::fill_n(w.reserved + start, need, 0xff);
        w.reserved[start] = uint8_t(need);
        return base(i) + start * unit;
    }
    return 0;
}
static bool release(unsigned i, uint32_t address) {
    const uint32_t offset = address - base(i);
    if (offset >= capacity || offset % unit) return false;
    auto& w = cache[i];
    std::lock_guard<std::mutex> guard(w.lock);
    const unsigned start = offset / unit, n = w.reserved[start];
    if (!n || n > blocks - start) return false;
    std::fill_n(w.reserved + start, n, 0);
    return true;
}
static uint32_t available(bool contiguous) {
    auto& w = cache[core()];
    std::lock_guard<std::mutex> guard(w.lock);
    uint32_t span = 0, largest = 0, total = 0;
    for (auto block : w.reserved) {
        if (block) { span = 0; continue; }
        total += unit;
        span += unit;
        largest = std::max(largest, span);
    }
    return contiguous ? largest : total;
}
static void copy(Cpu* c, bool store) {
    const uint32_t dst = arg(c, 0), src = arg(c, 1), count = arg(c, 2);
    const unsigned i = core();
    const uint32_t offset = (store ? src : dst) - base(i);
    const uint32_t bytes = (count ? count : 128u) * 32u;
    if (count > 128 || offset > capacity - bytes ||
        !cafe_sync::mapped(store ? dst : src, bytes)) {
        ret(c, UINT32_MAX);
        return;
    }
    auto& w = cache[i];
    {
        std::lock_guard<std::mutex> guard(w.lock);
        if (!w.dmaUsers) { ret(c, UINT32_MAX); return; }
        std::memmove(mem::ptr(dst), mem::ptr(src), bytes);
    }
    if (store) wwatch::hint(dst, bytes);
    ret(c, 0);
}
}
HLE(coreinit, LCAlloc) { ret(c, cafe_lc::allocate(cafe_lc::core(), arg(c, 0))); }
HLE(coreinit, LCGetAllocatableSize) { ret(c, cafe_lc::available(true)); }
HLE(coreinit, LCGetUnallocated) { ret(c, cafe_lc::available(false)); }
HLE(coreinit, LCHardwareIsAvailable) {
    ret(c, unsigned(threads::current_core()) < 3);
}
HLE(coreinit, LCIsDMAEnabled) {
    auto& w = cafe_lc::cache[cafe_lc::core()];
    std::lock_guard<std::mutex> guard(w.lock);
    ret(c, w.dmaUsers != 0);
}
// Transfers complete while holding the window lock. A query waits for any
// in-flight copy just like LCWaitDMAQueue; nothing remains queued afterwards.
HLE(coreinit, LCGetDMAQueueLength) {
    auto& w = cafe_lc::cache[cafe_lc::core()];
    std::lock_guard<std::mutex> guard(w.lock);
    ret(c, 0);
}
HLE(coreinit, LCDealloc) {
    ret(c, cafe_lc::release(cafe_lc::core(), arg(c, 0)) ? 0u : UINT32_MAX);
}
HLE(coreinit, LCEnableDMA) {
    auto& w = cafe_lc::cache[cafe_lc::core()];
    std::lock_guard<std::mutex> guard(w.lock);
    if (w.dmaUsers == UINT32_MAX) { ret(c, 0); return; }
    ++w.dmaUsers;
    ret(c, 1);
}
HLE(coreinit, LCDisableDMA) {
    auto& w = cafe_lc::cache[cafe_lc::core()];
    std::lock_guard<std::mutex> guard(w.lock);
    if (w.dmaUsers) --w.dmaUsers;
    ret(c, 0);
}
HLE(coreinit, LCLoadDMABlocks) { cafe_lc::copy(c, false); }
HLE(coreinit, LCStoreDMABlocks) { cafe_lc::copy(c, true); }
HLE(coreinit, LCWaitDMAQueue) {
    auto& w = cafe_lc::cache[cafe_lc::core()];
    std::lock_guard<std::mutex> guard(w.lock);
    ret(c, 0);
}
HLE(coreinit, OSGetForegroundBucket) {
    const uint32_t p = arg(c, 0), n = arg(c, 1);
    if ((p && !cafe_sync::mapped(p, 4)) || (n && !cafe_sync::mapped(n, 4))) {
        ret(c, 0);
        return;
    }
    if (p) st32(p, mem::kFgBucket);
    if (n) st32(n, mem::kFgBucketSize);
    ret(c, 1);
}
