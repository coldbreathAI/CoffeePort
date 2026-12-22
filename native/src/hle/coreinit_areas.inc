// Use the ranges actually backed by platform/core_switch.cpp. The optional
// output words must both be valid before writing either one.
extern "C" const unsigned nexo_code_end;
HLE(coreinit, OSGetMemBound) {
    const uint32_t type = arg(c, 0), address = arg(c, 1), size = arg(c, 2);
    if ((address && !cafe_sync::mapped(address, 4)) || (size && !cafe_sync::mapped(size, 4))) {
        ret(c, UINT32_MAX);
        return;
    }
    const uint32_t base = type == 1 ? mem::kMem1 : type == 2 ? mem::kMem2Start : 0;
    const uint32_t bytes = type == 1 ? mem::kMem1Size : type == 2 ? mem::kMem2End - mem::kMem2Start : 0;
    if (address) st32(address, base);
    if (size) st32(size, bytes);
    ret(c, base ? 0 : UINT32_MAX);
}
// Fixed CPU and DMA windows share storage. Never return a host pointer.
namespace cafe_memory {
static bool backed(uint32_t address, uint32_t bytes) {
    if (!bytes) return false;
    if (cafe_sync::mapped(address, bytes)) return true;
    const uint64_t end = uint64_t(address) + bytes;
    if (address >= 0x10000 && end <= nexo_code_end) return true;
    // Each of the three cores has its own 16 KiB locked cache window.
    return address >= 0xffc00000 && address < 0xffcc0000 &&
           uint64_t(address & 0x3ffff) + bytes <= 0x4000;
}
static void range(Cpu* c, uint32_t base, uint32_t length) {
    const auto address = arg(c, 0), size = arg(c, 1);
    if ((address && !backed(address, 4)) || (size && !backed(size, 4))) return;
    if (address) st32(address, base);
    if (size) st32(size, length);
}
}
#include "coreinit_vm.inc"
HLE(coreinit, DCTouchRange) {
    const auto p = arg(c, 0), n = arg(c, 1);
    if (!cafe_memory::backed(p, n)) return;
    // Prefetch is advisory. Limit work for ranges larger than a cache.
    for (uint32_t off = 0; off < n && off < 32768; off += 32)
        __builtin_prefetch(mem::ptr(p + off), 0, 3);
}
HLE(coreinit, ICInvalidateRange) {
    // Guest instructions are translated ahead of time. Only synchronize
    // the shared backing store, never invalidate host executable pages.
    if (cafe_memory::backed(arg(c, 0), arg(c, 1)))
        std::atomic_thread_fence(std::memory_order_seq_cst);
}
HLE(coreinit, OSGetDataPhysAddrRange) {
    cafe_memory::range(c, mem::kMem2Start, mem::kMem2End - mem::kMem2Start);
}

HLE(coreinit, CoreInitDefaultHeap) {
    // Startup already created these heaps before the user preinit hook.
    // Returning the original handles must never recreate live heaps.
    const auto one = arg(c, 0), fg = arg(c, 1), two = arg(c, 2);
    for (auto p : {one, fg, two}) if (p && !cafe_vm::valid(p, 4)) return;
    if (one) st32(one, g_mem1_heap);
    if (fg) st32(fg, g_fg_heap);
    if (two) st32(two, g_default_heap);
}

// AOT builds have no executable PPC codegen pool. WUT coreinit/codegen.h
// specifies zero outputs for an unavailable pool and failure on copy/switch.
HLE(coreinit, OSGetCodegenVirtAddrRange) { cafe_memory::range(c, 0, 0); }
// No core has an executable pool in this profile. Both mode bits stay clear.
HLE(coreinit, OSGetSecCodeGenMode) { ret(c, 0); }
HLE(coreinit, OSGetCodegenMode) { ret(c, 0); }
HLE(coreinit, OSGetCodegenCore) { ret(c, UINT32_MAX); }
HLE(coreinit, MEMiGetFreeStartForFrmHeap) {
    std::lock_guard<std::mutex> hold(g_mem_mutex);
    const auto it = g_frm.find(arg(c, 0));
    ret(c, it == g_frm.end() ? 0 : it->second->head);
}
HLE(coreinit, MEMiGetFreeEndForFrmHeap) {
    std::lock_guard<std::mutex> hold(g_mem_mutex);
    const auto it = g_frm.find(arg(c, 0));
    ret(c, it == g_frm.end() ? 0 : it->second->tail);
}
HLE(coreinit, OSCodegenCopy) { ret(c, false); }
HLE(coreinit, OSSwitchSecCodeGenMode) { ret(c, false); }
HLE(coreinit, OSGetForegroundBucketFreeArea) {
    // All of this runtime's foreground region is assigned to the application.
    hle_impl_coreinit_OSGetForegroundBucket(c);
}
HLE(coreinit, OSAllocFromSystem) { ret(c, mem_default_alloc(arg(c, 0), int32_t(arg(c, 1)))); }
HLE(coreinit, OSFreeToSystem) { if (arg(c, 0)) mem_default_free(arg(c, 0)); }
HLE(coreinit, MEMGetArena) {
    const uint32_t h = arg(c, 0);
    if (h >= mem::kMem1 && h < mem::kMem1 + mem::kMem1Size) ret(c, 0);
    else if (h >= mem::kFgBucket && h < mem::kFgBucket + mem::kFgBucketSize) ret(c, 8);
    else if (h >= mem::kMem2Start && h < mem::kMem2End) ret(c, 1);
    else ret(c, UINT32_MAX);
}
HLE(coreinit, MEMSetBaseHeapHandle) {
    const uint32_t arena = arg(c, 0), h = arg(c, 1);
    auto& base = cafe_startup::base;
    auto* slot = arena == 0 ? &base.mem1 : arena == 1 ? &base.mem2 : arena == 8 ? &base.foreground : nullptr;
    ret(c, slot ? slot->exchange(h) : 0);
}

// A MEMMemoryList stores guest object addresses. The links are embedded at
// the list's byte offset and may be different for two lists of the same data.
namespace cafe_list {
struct List {
    uint32_t p;
    bool valid() const { return cafe_sync::mapped(p, 12); }
    uint32_t link(uint32_t obj) const {
        const uint32_t off = ld16(p + 10);
        if (!obj || !cafe_sync::mapped(obj, off + 8)) return 0;
        const auto n = obj + off;
        return n + 8 <= p || n >= p + 12 ? n : 0;
    }
    uint32_t step(uint32_t obj, bool backwards) const {
        if (!valid()) return 0;
        if (!obj) return ld32(p + (backwards ? 4 : 0));
        const auto n = link(obj);
        return n ? ld32(n + (backwards ? 0 : 4)) : 0;
    }
    void insert(uint32_t before, uint32_t obj) const {
        if (!valid() || ld16(p + 8) == UINT16_MAX) return;
        const auto n = link(obj), after = link(before);
        if (!n || (before && !after) || before == obj) return;
        const auto prev = after ? ld32(after) : ld32(p + 4);
        const auto prior = link(prev);
        if (prev == obj || (prev && !prior) || ld32(prior ? prior + 4 : p) != before) return;
        st32(n, prev);
        st32(n + 4, before);
        st32(prior ? prior + 4 : p, obj);
        st32(after ? after : p + 4, obj);
        st16(p + 8, ld16(p + 8) + 1);
    }
    void remove(uint32_t obj) const {
        if (!valid() || !ld16(p + 8)) return;
        const auto n = link(obj);
        if (!n) return;
        const auto prev = ld32(n), next = ld32(n + 4);
        const auto prior = link(prev), after = link(next);
        if ((prev && !prior) || (next && !after) || obj == prev || obj == next) return;
        const auto forward = prior ? prior + 4 : p, back = after ? after : p + 4;
        if (ld32(forward) != obj || ld32(back) != obj) return;
        st32(forward, next);
        st32(back, prev);
        st64(n, 0);
        st16(p + 8, ld16(p + 8) - 1);
    }
};
}
HLE(coreinit, MEMInitList) {
    const auto p = arg(c, 0);
    if (!cafe_sync::mapped(p, 12)) return;
    st64(p, 0);
    st16(p + 8, 0);
    st16(p + 10, uint16_t(arg(c, 1)));
}
HLE(coreinit, MEMAppendListObject) { cafe_list::List{arg(c, 0)}.insert(0, arg(c, 1)); }
HLE(coreinit, MEMPrependListObject) {
    cafe_list::List list{arg(c, 0)};
    list.insert(list.step(0, false), arg(c, 1));
}
HLE(coreinit, MEMInsertListObject) { cafe_list::List{arg(c, 0)}.insert(arg(c, 1), arg(c, 2)); }
HLE(coreinit, MEMRemoveListObject) { cafe_list::List{arg(c, 0)}.remove(arg(c, 1)); }
HLE(coreinit, MEMGetPrevListObject) { ret(c, cafe_list::List{arg(c, 0)}.step(arg(c, 1), true)); }
HLE(coreinit, MEMGetNextListObject) { ret(c, cafe_list::List{arg(c, 0)}.step(arg(c, 1), false)); }
HLE(coreinit, MEMGetNthListObject) {
    cafe_list::List list{arg(c, 0)};
    const uint16_t n = uint16_t(arg(c, 1));
    if (!list.valid() || n >= ld16(list.p + 8)) { ret(c, 0); return; }
    uint32_t item = list.step(0, false);
    for (unsigned i = 0; i < n && item; ++i) item = list.step(item, false);
    ret(c, item);
}
