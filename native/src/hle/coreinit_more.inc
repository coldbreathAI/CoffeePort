// SPDX-License-Identifier: MPL-2.0
// Cafe word operations must also be atomic against recompiled lwarx/stwcx.
// The compare/exchange works on host bytes. Arithmetic uses guest byte order.
namespace cafe_atomic {
static uint32_t* word(uint32_t p) {
    if ((p & 3) || !cafe_sync::mapped(p, 4)) return nullptr;
    return reinterpret_cast<uint32_t*>(mem::ptr(p));
}

static bool exchange(uint32_t p, uint32_t* ptr, uint32_t& raw, uint32_t value) {
    const bool ok = __atomic_compare_exchange_n(ptr, &raw, __builtin_bswap32(value),
                                               false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
#ifdef WWHD_WRITE_WATCH
    if (ok && WWHD_WW_HIT(p, 4)) wwhd_ww_note(p, 4);
#else
    (void)p;
#endif
    return ok;
}

static void compare(Cpu* c, uint32_t observed) {
    const uint32_t p = arg(c, 0);
    auto* ptr = word(p);
    if (!ptr || (observed && !cafe_sync::mapped(observed, 4))) {
        ret(c, 0);
        return;
    }
    uint32_t raw = __builtin_bswap32(arg(c, 1));
    const bool ok = exchange(p, ptr, raw, arg(c, 2));
    if (observed && observed != p) st32(observed, __builtin_bswap32(raw));
    ret(c, ok);
}

template<class Update>
static uint32_t modify(uint32_t p, Update update) {
    auto* ptr = word(p);
    if (!ptr) return 0;
    uint32_t raw = __atomic_load_n(ptr, __ATOMIC_SEQ_CST);
    for (;;) {
        const uint32_t old = __builtin_bswap32(raw);
        if (exchange(p, ptr, raw, update(old))) return old;
    }
}

// Share the lock with Get/Add/Swap/CompareAndSwapEx64, including packed data.
template<class Update>
static uint64_t modify64(uint32_t p, Update update) {
    if (!cafe_sync::mapped(p, 8)) return 0;
    std::lock_guard<std::mutex> hold(cafe_atomic64);
    const uint64_t old = ld64(p);
    st64(p, update(old));
    return old;
}
}  // namespace cafe_atomic

HLE(coreinit, OSCompareAndSwapAtomic) { cafe_atomic::compare(c, 0); }
HLE(coreinit, OSCompareAndSwapAtomicEx) { cafe_atomic::compare(c, arg(c, 3)); }
HLE(coreinit, OSSwapAtomic) {
    ret(c, cafe_atomic::modify(arg(c, 0), [v = arg(c, 1)](uint32_t) { return v; }));
}
HLE(coreinit, OSAddAtomic) {
    ret(c, cafe_atomic::modify(arg(c, 0), [v = arg(c, 1)](uint32_t x) { return x + v; }));
}
HLE(coreinit, OSAndAtomic) {
    ret(c, cafe_atomic::modify(arg(c, 0), [v = arg(c, 1)](uint32_t x) { return x & v; }));
}
HLE(coreinit, OSOrAtomic) {
    ret(c, cafe_atomic::modify(arg(c, 0), [v = arg(c, 1)](uint32_t x) { return x | v; }));
}
HLE(coreinit, OSXorAtomic) {
    ret(c, cafe_atomic::modify(arg(c, 0), [v = arg(c, 1)](uint32_t x) { return x ^ v; }));
}
HLE(coreinit, OSTestAndSetAtomic) {
    const uint32_t mask = 1u << (arg(c, 1) & 31);
    const uint32_t old = cafe_atomic::modify(arg(c, 0), [mask](uint32_t x) { return x | mask; });
    ret(c, (old & mask) != 0);
}
HLE(coreinit, OSTestAndClearAtomic) {
    const uint32_t mask = 1u << (arg(c, 1) & 31);
    const uint32_t old = cafe_atomic::modify(arg(c, 0), [mask](uint32_t x) { return x & ~mask; });
    ret(c, (old & mask) != 0);
}

HLE(coreinit, OSSetAtomic64) {
    ret64(c, cafe_atomic::modify64(arg(c, 0), [v = arg64(c, 5)](uint64_t) { return v; }));
}
HLE(coreinit, OSCompareAndSwapAtomic64) {
    const uint32_t p = arg(c, 0);
    if (!cafe_sync::mapped(p, 8)) { ret(c, 0); return; }
    std::lock_guard<std::mutex> hold(cafe_atomic64);
    const bool ok = ld64(p) == arg64(c, 5);
    if (ok) st64(p, arg64(c, 7));
    ret(c, ok);
}
// Match CoffeePort's OSAddAtomic64 and Cemu's fetch semantics for AND/OR.
HLE(coreinit, OSAndAtomic64) {
    ret64(c, cafe_atomic::modify64(arg(c, 0), [v = arg64(c, 5)](uint64_t x) { return x & v; }));
}
HLE(coreinit, OSOrAtomic64) {
    ret64(c, cafe_atomic::modify64(arg(c, 0), [v = arg64(c, 5)](uint64_t x) { return x | v; }));
}
HLE(coreinit, OSXorAtomic64) {
    ret64(c, cafe_atomic::modify64(arg(c, 0), [v = arg64(c, 5)](uint64_t x) { return x ^ v; }));
}
HLE(coreinit, OSTestAndSetAtomic64) {
    const uint64_t mask = 1ull << (arg(c, 1) & 63);
    const uint64_t old = cafe_atomic::modify64(arg(c, 0), [mask](uint64_t x) { return x | mask; });
    ret(c, (old & mask) != 0);
}
HLE(coreinit, OSTestAndClearAtomic64) {
    const uint64_t mask = 1ull << (arg(c, 1) & 63);
    const uint64_t old = cafe_atomic::modify64(arg(c, 0), [mask](uint64_t x) { return x & ~mask; });
    ret(c, (old & mask) != 0);
}
