// coreinit MEM heaps and memory utilities. Expanded and frame heaps use
// host bookkeeping. Block heaps keep their descriptor lists in guest memory.
#include <algorithm>
#include <map>
#include <mutex>
#include <unordered_map>

#include "../runtime.h"
#include "../write_watch.h"

#ifdef NEXO_GENERIC
#include "../rpx_preinit.h"
#include "coreinit_generic_range.inc"
#include "coreinit_lc.inc"
HLE(coreinit, LCGetMaxSize) { ret(c, cafe_lc::capacity); }

// Cafe aligns 64-bit arguments to odd GPRs. The guest words are big endian.
// The shared gate also covers packed words, for which a native ARM exclusive
// access could fault. No guest calls or blocking operations inside the gate.
static std::mutex cafe_atomic64;

HLE(coreinit, OSGetAtomic64) {
    const uint32_t p = arg(c, 0);
    if (!cafe_sync::mapped(p, 8)) { ret64(c, 0); return; }
    std::lock_guard<std::mutex> hold(cafe_atomic64);
    ret64(c, ld64(p));
}

HLE(coreinit, OSAddAtomic64) {
    const uint32_t p = arg(c, 0);
    if (!cafe_sync::mapped(p, 8)) { ret64(c, 0); return; }
    const uint64_t delta = arg64(c, 5);
    std::lock_guard<std::mutex> hold(cafe_atomic64);
    const uint64_t old = ld64(p);
    st64(p, old + delta);
    ret64(c, old);
}

HLE(coreinit, OSSwapAtomic64) {
    const uint32_t p = arg(c, 0);
    if (!cafe_sync::mapped(p, 8)) { ret64(c, 0); return; }
    const uint64_t replacement = arg64(c, 5);
    std::lock_guard<std::mutex> hold(cafe_atomic64);
    const uint64_t old = ld64(p);
    st64(p, replacement);
    ret64(c, old);
}

HLE(coreinit, OSCompareAndSwapAtomicEx64) {
    const uint32_t p = arg(c, 0), observed = c->r[9];
    if (!cafe_sync::mapped(p, 8) || (observed && !cafe_sync::mapped(observed, 8))) {
        ret(c, 0);
        return;
    }
    const uint64_t expected = arg64(c, 5), replacement = arg64(c, 7);
    std::lock_guard<std::mutex> hold(cafe_atomic64);
    const uint64_t old = ld64(p);
    if (observed) st64(observed, old);
    if (old == expected) st64(p, replacement);
    ret(c, old == expected);
}
#include "coreinit_more.inc"
#endif

namespace {

// Negative alignments allocate from the end. Keep the magnitude a power of
// two, including when a guest supplies INT_MIN, without signed overflow.
uint32_t alignment(int32_t value) {
    uint32_t a = value < 0 ? 0u - uint32_t(value) : uint32_t(value);
    if (a < 4) return 4;
    return (a & (a - 1)) == 0 ? a : 0;
}

uint32_t heap_fill[] = {0xc3c3c3c3, 0xf3f3f3f3, 0xd3d3d3d3};
void fill_block(uint32_t p, uint32_t size, uint32_t flags, unsigned phase) {
    if (phase == 1 && (flags & 1)) memset(mem::ptr(p), 0, size);
    else if (flags & 2) {
        const uint32_t word = heap_fill[phase];
        for (uint32_t i = 0; i + 4 <= size; i += 4) st32(p + i, word);
        for (uint32_t i = size & ~3u; i < size; ++i) st8(p + i, word >> (24 - 8 * (i & 3)));
    }
}

struct ExpHeap {
    uint32_t start, end;                 // managed range
    std::map<uint32_t, uint32_t> free;   // addr -> size
    std::unordered_map<uint32_t, uint32_t> attrs;  // low 16: group, bit 16: from end
    uint16_t mode = 0, group = 0;
    uint32_t flags = 0;
    std::unordered_map<uint32_t, std::pair<uint32_t, uint32_t>> blocks;  // user addr -> {block start, block size}

    void init(uint32_t s, uint32_t e) {
        start = s;
        end = e;
        free.clear();
        blocks.clear();
        free[s] = e - s;
    }

    uint32_t alloc(uint32_t size, int32_t align) {
        if (size > end - start || size > UINT32_MAX - 3) return 0;
        size = (size + 3) & ~3u;
        if (size == 0) size = 4;
        bool from_top = align < 0;
        uint32_t a = alignment(align);
        if (!a) return 0;
        if (mode == 1) {
            auto best = free.end();
            uint32_t result = 0;
            for (auto it = free.begin(); it != free.end(); ++it) {
                const auto [base, span] = *it;
                if (span < size || (best != free.end() &&
                    (span > best->second || (!from_top && span == best->second)))) continue;
                const uint32_t p = from_top ? (base + span - size) & ~(a - 1)
                                            : (base + a - 1) & ~(a - 1);
                if (p < base || p - base > span - size) continue;
                result = p;
                best = it;
            }
            if (best != free.end()) take(best, result, size, from_top);
            return result;
        }
        if (!from_top) {
            for (auto it = free.begin(); it != free.end(); ++it) {
                uint32_t bs = it->first, bsz = it->second;
                uint32_t user = (bs + a - 1) & ~(a - 1);
                if (user < bs || size > bsz || user - bs > bsz - size) continue;
                take(it, user, size);
                return user;
            }
        } else {
            for (auto it = free.rbegin(); it != free.rend(); ++it) {
                uint32_t bs = it->first, bsz = it->second;
                if (bsz < size) continue;
                uint32_t user = (bs + bsz - size) & ~(a - 1);
                if (user < bs) continue;
                take(std::prev(it.base()), user, size, true);
                return user;
            }
        }
        return 0;
    }

    void take(std::map<uint32_t, uint32_t>::iterator it, uint32_t user, uint32_t size, bool reverse = false) {
        uint32_t bs = it->first, bsz = it->second;
        free.erase(it);
        if (user > bs) free[bs] = user - bs;
        uint32_t tail = bs + bsz - (user + size);
        if (tail) free[user + size] = tail;
        blocks[user] = {user, size};
        if (group || reverse) attrs[user] = group | (uint32_t(reverse) << 16);
        fill_block(user, size, flags, 1);
    }

    bool release(uint32_t user) {
        auto it = blocks.find(user);
        if (it == blocks.end()) return false;
        uint32_t s = it->second.first, sz = it->second.second;
        blocks.erase(it);
        if (!attrs.empty()) attrs.erase(user);
        fill_block(s, sz, flags, 2);
        recycle(s, sz);
        return true;
    }
    void recycle(uint32_t s, uint32_t sz) {
        // insert and coalesce
        auto n = free.emplace(s, sz).first;
        if (n != free.begin()) {
            auto p = std::prev(n);
            if (p->first + p->second == n->first) {
                p->second += n->second;
                free.erase(n);
                n = p;
            }
        }
        auto nx = std::next(n);
        if (nx != free.end() && n->first + n->second == nx->first) {
            n->second += nx->second;
            free.erase(nx);
        }
    }

    uint32_t total_free() const {
        uint32_t t = 0;
        for (auto& f : free) t += f.second;
        return t;
    }
    uint32_t largest(uint32_t a) const {
        if (!a) return 0;
        uint32_t best = 0;
        for (auto& f : free) {
            uint32_t user = (f.first + a - 1) & ~(a - 1);
            if (user >= f.first && user < f.first + f.second) best = std::max(best, f.first + f.second - user);
        }
        return best & ~3u;
    }
};

struct FrmHeap {
    uint32_t start, end, head, tail;
};

std::mutex g_mem_mutex;
std::unordered_map<uint32_t, ExpHeap*> g_exp;
std::unordered_map<uint32_t, FrmHeap*> g_frm;
uint32_t g_default_heap = 0, g_mem1_heap = 0, g_fg_heap = 0;

constexpr uint32_t kHeapHeader = 0x40;
constexpr uint32_t kFrameHeader = 0x4C;

void sync_frame(uint32_t heap, const FrmHeap& frame) {
    st32(heap + 0x40, frame.head);
    st32(heap + 0x44, frame.tail);
}

uint32_t create_exp(uint32_t start, uint32_t size, uint32_t flags = 0) {
    if (!start || size <= kHeapHeader || size > UINT32_MAX - start) return 0;
#ifdef NEXO_GENERIC
    if (!cafe_sync::mapped(start, size)) return 0;
#endif
    auto* h = new ExpHeap();
    h->init(start + kHeapHeader, start + size);
    h->flags = flags;
    st32(start + 0x18, h->start);
    st32(start + 0x1c, h->end);
    st32(start + 0x30, flags);
    st32(start, 0x45585048);  // "EXPH"
    delete g_exp[start];
    g_exp[start] = h;
    return start;
}

uint32_t create_frm(uint32_t start, uint32_t size, uint32_t flags = 0) {
    if (!start || size <= kFrameHeader || size > UINT32_MAX - start) return 0;
#ifdef NEXO_GENERIC
    if (!cafe_sync::mapped(start, size)) return 0;
#endif
    auto* h = new FrmHeap{start + kFrameHeader, start + size, start + kFrameHeader, start + size};
    st32(start, 0x46524D48);  // "FRMH"
    st32(start + 0x18, h->start);
    st32(start + 0x1c, h->end);
    st32(start + 0x30, flags);
    sync_frame(start, *h);
    st32(start + 0x48, 0);
    delete g_frm[start];
    g_frm[start] = h;
    return start;
}

uint32_t exp_alloc(uint32_t heap, uint32_t size, int32_t align) {
    std::lock_guard<std::mutex> lk(g_mem_mutex);
    auto it = g_exp.find(heap);
    if (it == g_exp.end()) {
        LOG("[mem] alloc from unknown exp heap %08X", heap);
        return 0;
    }
    uint32_t p = it->second->alloc(size, align);
    TRACE("[mem] exp alloc heap=%08X size=%X align=%d -> %08X", heap, size, align, p);
    if (!p) LOG("[mem] exp heap %08X out of memory (size %X align %d, free %X)", heap, size, align, it->second->total_free());
    return p;
}

uint32_t frm_alloc(uint32_t heap, uint32_t size, int32_t align) {
    std::lock_guard<std::mutex> lk(g_mem_mutex);
    auto it = g_frm.find(heap);
    if (it == g_frm.end()) return 0;
    FrmHeap* h = it->second;
    const uint32_t a = alignment(align);
    if (!a || size > UINT32_MAX - 3) return 0;
    size = std::max((size + 3) & ~3u, 4u);
    if (size > h->tail - h->head) return 0;
    if (align >= 0) {
        uint32_t p = (h->head + a - 1) & ~(a - 1);
        if (p < h->head || p > h->tail - size) return 0;
        h->head = p + size;
        fill_block(p, size, ld32(heap + 0x30), 1);
        sync_frame(heap, *h);
        return p;
    }
    uint32_t p = (h->tail - size) & ~(a - 1);
    if (p < h->head) return 0;
    h->tail = p;
    fill_block(p, size, ld32(heap + 0x30), 1);
    sync_frame(heap, *h);
    return p;
}

}  // namespace

#ifdef NEXO_GENERIC
#include "coreinit_block_heap.inc"
#endif

// called at boot by main
void mem_setup_heaps(uint32_t data_end) {
    if (data_end < mem::kMem2Start || data_end >= mem::kMem2End - 0x1000)
        fatal("Invalid MEM2 data end %08X", data_end);
    uint32_t start = (data_end + 0xFFF) & ~0xFFFu;
    g_default_heap = create_exp(start, mem::kMem2End - start);
    g_mem1_heap = create_frm(mem::kMem1, mem::kMem1Size);
    g_fg_heap = create_frm(mem::kFgBucket, mem::kFgBucketSize);
#ifdef NEXO_GENERIC
    cafe_startup::base.publish(g_mem1_heap, g_fg_heap, g_default_heap);
#endif
    LOG("[mem] default heap %08X-%08X", start, mem::kMem2End);
}

uint32_t mem_default_alloc(uint32_t size, int32_t align) { return exp_alloc(g_default_heap, size, align); }
void mem_default_free(uint32_t p) {
    std::lock_guard<std::mutex> lk(g_mem_mutex);
    g_exp[g_default_heap]->release(p);
}

// default heap function pointers (data imports)
static void default_alloc(Cpu* c) { ret(c, mem_default_alloc(arg(c, 0), 0x40)); }
static void default_alloc_ex(Cpu* c) { ret(c, mem_default_alloc(arg(c, 0), (int32_t)arg(c, 1))); }
static void default_free(Cpu* c) { if (arg(c, 0)) mem_default_free(arg(c, 0)); }

void mem_init_data_imports(uint32_t alloc_slot, uint32_t alloc_ex_slot, uint32_t free_slot) {
    if (alloc_slot) st32(alloc_slot, dispatch::register_host(default_alloc, "MEMAllocFromDefaultHeap"));
    if (alloc_ex_slot) st32(alloc_ex_slot, dispatch::register_host(default_alloc_ex, "MEMAllocFromDefaultHeapEx"));
    if (free_slot) st32(free_slot, dispatch::register_host(default_free, "MEMFreeToDefaultHeap"));
}

HLE(coreinit, MEMCreateExpHeapEx) {
    std::lock_guard<std::mutex> lk(g_mem_mutex);
    TRACE("[mem] MEMCreateExpHeapEx(%08X, %X)", arg(c, 0), arg(c, 1));
    ret(c, create_exp(arg(c, 0), arg(c, 1), arg(c, 2)));
}
HLE(coreinit, MEMDestroyExpHeap) {
    std::lock_guard<std::mutex> lk(g_mem_mutex);
    auto it = g_exp.find(arg(c, 0));
    if (it != g_exp.end()) { delete it->second; g_exp.erase(it); }
    ret(c, arg(c, 0));
}
HLE(coreinit, MEMAllocFromExpHeapEx) { ret(c, exp_alloc(arg(c, 0), arg(c, 1), (int32_t)arg(c, 2))); }
HLE(coreinit, MEMFreeToExpHeap) {
    std::lock_guard<std::mutex> lk(g_mem_mutex);
    auto it = g_exp.find(arg(c, 0));
    if (it != g_exp.end() && arg(c, 1)) it->second->release(arg(c, 1));
}
HLE(coreinit, MEMGetAllocatableSizeForExpHeapEx) {
    std::lock_guard<std::mutex> lk(g_mem_mutex);
    auto it = g_exp.find(arg(c, 0));
    int32_t a = (int32_t)arg(c, 1);
    uint32_t r = it == g_exp.end() ? 0 : it->second->largest(alignment(a));
    TRACE("[mem] allocatable(heap=%08X align=%d) -> %X", arg(c, 0), a, r);
    ret(c, r);
}
HLE(coreinit, MEMGetTotalFreeSizeForExpHeap) {
    std::lock_guard<std::mutex> lk(g_mem_mutex);
    auto it = g_exp.find(arg(c, 0));
    ret(c, it == g_exp.end() ? 0 : it->second->total_free());
}

// The game may call either the MEM entry points or the allocator's own
// function table. Both paths use the same host bookkeeping and guest ABI.
static void allocator_alloc(Cpu* c) {
    const auto a = arg(c, 0);
    ret(c, exp_alloc(ld32(a + 4), arg(c, 1), int32_t(ld32(a + 8))));
}

static void allocator_free(Cpu* c) {
    const auto heap = ld32(arg(c, 0) + 4);
    std::lock_guard<std::mutex> lk(g_mem_mutex);
    auto it = g_exp.find(heap);
    if (it != g_exp.end() && arg(c, 1)) it->second->release(arg(c, 1));
}

HLE(coreinit, MEMInitAllocatorForExpHeap) {
    if (!arg(c, 0)) return;
    static const uint32_t table = [] {
        const uint32_t addr = mem::runtime_alloc(8, 4);
        st32(addr, dispatch::register_host(allocator_alloc, "MEMAllocatorAllocExp"));
        st32(addr + 4, dispatch::register_host(allocator_free, "MEMAllocatorFreeExp"));
        return addr;
    }();
    const auto a = arg(c, 0);
    st32(a, table);
    st32(a + 4, arg(c, 1));
    st32(a + 8, arg(c, 2));
    st32(a + 12, 0);
}

HLE(coreinit, MEMAllocFromAllocator) {
    const auto a = arg(c, 0);
    const auto table = a ? ld32(a) : 0;
    const auto fn = table ? ld32(table) : 0;
    ret(c, fn ? guest_call(c, fn, {a, arg(c, 1)}) : 0);
}

HLE(coreinit, MEMFreeToAllocator) {
    const auto a = arg(c, 0);
    const auto table = a ? ld32(a) : 0;
    const auto fn = table ? ld32(table + 4) : 0;
    if (fn && arg(c, 1)) guest_call(c, fn, {a, arg(c, 1)});
}

HLE(coreinit, MEMCreateFrmHeapEx) {
    std::lock_guard<std::mutex> lk(g_mem_mutex);
    TRACE("[mem] MEMCreateFrmHeapEx(%08X, %X)", arg(c, 0), arg(c, 1));
    ret(c, create_frm(arg(c, 0), arg(c, 1), arg(c, 2)));
}
HLE(coreinit, MEMDestroyFrmHeap) {
    std::lock_guard<std::mutex> lk(g_mem_mutex);
    const auto it = g_frm.find(arg(c, 0));
    if (it != g_frm.end()) { delete it->second; g_frm.erase(it); }
    ret(c, arg(c, 0));
}
HLE(coreinit, MEMAllocFromFrmHeapEx) {
    uint32_t p = frm_alloc(arg(c, 0), arg(c, 1), (int32_t)arg(c, 2));
    TRACE("[mem] frm alloc heap=%08X size=%X align=%d -> %08X", arg(c, 0), arg(c, 1), (int32_t)arg(c, 2), p);
    ret(c, p);
}
HLE(coreinit, MEMFreeToFrmHeap) {
    std::lock_guard<std::mutex> lk(g_mem_mutex);
    const uint32_t heap = arg(c, 0), mode = arg(c, 1);
    auto it = g_frm.find(heap);
    if (it == g_frm.end()) return;
    FrmHeap& h = *it->second;
    if (mode & 1) { h.head = h.start; st32(heap + 0x48, 0); }
    if (mode & 2) h.tail = h.end;
    sync_frame(heap, h);
}
HLE(coreinit, MEMGetAllocatableSizeForFrmHeapEx) {
    std::lock_guard<std::mutex> lk(g_mem_mutex);
    auto it = g_frm.find(arg(c, 0));
    if (it == g_frm.end()) { ret(c, 0); return; }
    uint32_t a = alignment(int32_t(arg(c, 1)));
    if (!a) { ret(c, 0); return; }
    uint32_t p = (it->second->head + a - 1) & ~(a - 1);
    uint32_t r = p >= it->second->head && p < it->second->tail ? (it->second->tail - p) & ~3u : 0;
    TRACE("[mem] frm allocatable(heap=%08X) -> %X", arg(c, 0), r);
    ret(c, r);
}

HLE(coreinit, MEMGetBaseHeapHandle) {
    // base heap slots: 0 = MEM1, 1 = MEM2 (default heap), 8 = foreground bucket
    uint32_t arena = arg(c, 0);
#ifdef NEXO_GENERIC
    ret(c, cafe_startup::base.get(arena));
#else
    ret(c, arena == 0 ? g_mem1_heap : arena == 1 ? g_default_heap : arena == 8 ? g_fg_heap : 0);
#endif
}

#ifdef NEXO_GENERIC
#include "coreinit_areas.inc"
#include "coreinit_unit.inc"
#include "coreinit_heap_state.inc"
#include "coreinit_ipc_pool.inc"
#include "coreinit_handles.inc"
#endif

#ifdef WWHD_WRITE_WATCH
#include <functional>
void wwhd_ww_block(const char* name, uint32_t lr, uint32_t dst, uint32_t n, const std::function<void()>& op);  // guest_write_watch.cpp
#endif
#ifdef WWHD_WRITE_WATCH
HLE(coreinit, OSBlockMove) { wwhd_ww_block("OSBlockMove", c->lr, arg(c, 0), arg(c, 2), [&] { memmove(mem::ptr(arg(c, 0)), mem::ptr(arg(c, 1)), arg(c, 2)); }); ret(c, arg(c, 0)); }
#else
HLE(coreinit, OSBlockMove) { memmove(mem::ptr(arg(c, 0)), mem::ptr(arg(c, 1)), arg(c, 2)); ret(c, arg(c, 0)); }
#endif
#ifdef WWHD_WRITE_WATCH
HLE(coreinit, OSBlockSet) { wwhd_ww_block("OSBlockSet", c->lr, arg(c, 0), arg(c, 2), [&] { memset(mem::ptr(arg(c, 0)), (int)arg(c, 1), arg(c, 2)); }); ret(c, arg(c, 0)); }
#else
HLE(coreinit, OSBlockSet) { memset(mem::ptr(arg(c, 0)), (int)arg(c, 1), arg(c, 2)); ret(c, arg(c, 0)); }
#endif
#ifdef WWHD_WRITE_WATCH
HLE(coreinit, memcpy) { wwhd_ww_block("memcpy", c->lr, arg(c, 0), arg(c, 2), [&] { memcpy(mem::ptr(arg(c, 0)), mem::ptr(arg(c, 1)), arg(c, 2)); }); ret(c, arg(c, 0)); }
#else
HLE(coreinit, memcpy) { memcpy(mem::ptr(arg(c, 0)), mem::ptr(arg(c, 1)), arg(c, 2)); ret(c, arg(c, 0)); }
#endif
#ifdef WWHD_WRITE_WATCH
HLE(coreinit, memmove) { wwhd_ww_block("memmove", c->lr, arg(c, 0), arg(c, 2), [&] { memmove(mem::ptr(arg(c, 0)), mem::ptr(arg(c, 1)), arg(c, 2)); }); ret(c, arg(c, 0)); }
#else
HLE(coreinit, memmove) { memmove(mem::ptr(arg(c, 0)), mem::ptr(arg(c, 1)), arg(c, 2)); ret(c, arg(c, 0)); }
#endif
#ifdef WWHD_WRITE_WATCH
HLE(coreinit, memset) { wwhd_ww_block("memset", c->lr, arg(c, 0), arg(c, 2), [&] { memset(mem::ptr(arg(c, 0)), (int)arg(c, 1), arg(c, 2)); }); ret(c, arg(c, 0)); }
#else
HLE(coreinit, memset) { memset(mem::ptr(arg(c, 0)), (int)arg(c, 1), arg(c, 2)); ret(c, arg(c, 0)); }
#endif

// caches are coherent on the host. Flushes and stores are the game saying "the GPU will read what I
// wrote here": a hint for the Vulkan buffer cache (write_watch.h; a no-op unless it is on).
HLE(coreinit, DCFlushRange) { wwatch::hint(arg(c, 0), arg(c, 1)); }
HLE(coreinit, DCFlushRangeNoSync) { wwatch::hint(arg(c, 0), arg(c, 1)); }
HLE(coreinit, DCInvalidateRange) {}
HLE(coreinit, DCStoreRange) { wwatch::hint(arg(c, 0), arg(c, 1)); }
HLE(coreinit, DCStoreRangeNoSync) { wwatch::hint(arg(c, 0), arg(c, 1)); }
HLE(coreinit, DCZeroRange) { memset(mem::ptr(arg(c, 0) & ~31u), 0, ((arg(c, 0) & 31) + arg(c, 1) + 31) & ~31u); }
HLE(coreinit, OSIsAddressRangeDCValid) { ret(c, 1); }

// ---------------------------------------------------------------- save states: heap bookkeeping
#include <algorithm>
#include <vector>

#include "../savestate.h"
#include "state_metadata_validation.h"
void mem_ss_save(ss::Writer& w) {
    std::lock_guard<std::mutex> lk(g_mem_mutex);
    w.u32(g_default_heap);
    w.u32(g_mem1_heap);
    w.u32(g_fg_heap);
    std::vector<uint32_t> keys;
    for (auto& [k, h] : g_exp) keys.push_back(k);
    std::sort(keys.begin(), keys.end());
    w.u32((uint32_t)keys.size());
    for (uint32_t k : keys) {
        ExpHeap* h = g_exp[k];
        w.u32(k);
        w.u32(h->start);
        w.u32(h->end);
        w.u32((uint32_t)h->free.size());
        for (auto& [a, n] : h->free) { w.u32(a); w.u32(n); }
        std::vector<std::pair<uint32_t, std::pair<uint32_t, uint32_t>>> b(h->blocks.begin(), h->blocks.end());
        std::sort(b.begin(), b.end());
        w.u32((uint32_t)b.size());
        for (auto& [u, v] : b) { w.u32(u); w.u32(v.first); w.u32(v.second); }
    }
    keys.clear();
    for (auto& [k, h] : g_frm) keys.push_back(k);
    std::sort(keys.begin(), keys.end());
    w.u32((uint32_t)keys.size());
    for (uint32_t k : keys) {
        w.u32(k);
        w.pod(*g_frm[k]);
    }
}

bool mem_ss_validate(ss::Reader r, std::string& why) {
    static_assert(sizeof(FrmHeap)==4*sizeof(uint32_t),"update full-state heap preflight for a new frame-heap schema");
    if (!ss::metadata::heaps(r)) { why = "corrupt mem section"; return false; }
    return true;
}

bool mem_ss_check(ss::Reader r, std::string& why) {
    if (!mem_ss_validate(r,why)) return false;
    std::lock_guard<std::mutex> lk(g_mem_mutex);
    uint32_t d = r.u32(), m1 = r.u32(), fg = r.u32();
    if (d != g_default_heap || m1 != g_mem1_heap || fg != g_fg_heap) { why = "the base heaps differ (different game build?)"; return false; }
    return r.ok;
}

void mem_ss_load(ss::Reader& r) {
    std::lock_guard<std::mutex> lk(g_mem_mutex);
    g_default_heap = r.u32();
    g_mem1_heap = r.u32();
    g_fg_heap = r.u32();
    for (auto& [k, h] : g_exp) delete h;
    g_exp.clear();
    uint32_t n = r.u32();
    for (uint32_t i = 0; i < n && r.ok; i++) {
        uint32_t k = r.u32();
        auto* h = new ExpHeap();
        h->start = r.u32();
        h->end = r.u32();
        uint32_t nf = r.u32();
        for (uint32_t j = 0; j < nf && r.ok; j++) {
            uint32_t a = r.u32();
            h->free[a] = r.u32();
        }
        uint32_t nb = r.u32();
        for (uint32_t j = 0; j < nb && r.ok; j++) {
            uint32_t u = r.u32(), s = r.u32(), z = r.u32();
            h->blocks[u] = {s, z};
        }
        g_exp[k] = h;
    }
    for (auto& [k, h] : g_frm) delete h;
    g_frm.clear();
    n = r.u32();
    for (uint32_t i = 0; i < n && r.ok; i++) {
        uint32_t k = r.u32();
        g_frm[k] = new FrmHeap(r.pod<FrmHeap>());
    }
}
