// WUT coreinit/memorymap.h uses 128 KiB Cafe pages. Map one physical
// page into at most one guest slot, moving its contents between unbound
// slots on remap. AOT loads and stores remain ordinary direct accesses.
// No host pointers, executable aliases or host permission changes.
namespace mem { bool try_runtime_alloc(uint32_t address, uint32_t bytes, uint32_t headroom); }

namespace cafe_vm {
constexpr uint32_t page_size = 128u << 10;
constexpr uint32_t page_count = 64;
constexpr uint32_t capacity = page_size * page_count;
constexpr uint32_t headroom = 32u << 20;
constexpr uint32_t alignment = 1u << 20;
enum Mode : uint32_t { Invalid = 0, Writable = 2, Free = 3, Reserved = 4 };
struct Page {
    uint32_t allocation = 0;    // First page address, zero while free.
    uint32_t physical = 0;      // Physical page number, even when unmapped.
    bool mapped = false;
};
static std::mutex gate;
static uint32_t start;
static Page slots[page_count];
// The optional overlay shares this existing pool. It is not a second
// reservation or a permanent reduction in the guest's available memory.
static uint32_t overlay;
constexpr uint32_t overlay_size = capacity / 4;

// Only calculate a possible base. Querying the ranges never reserves memory.
// The first valid allocation reserves the pool through the shared cursor.
// Afterwards all allocations, including reuse of freed pages, stay in it.
static uint32_t candidate() {
    if (start) return start;
    const auto p = (uint64_t(mem::runtime_top()) + alignment - 1) & ~uint64_t(alignment - 1);
    return p + capacity + headroom <= mem::kHostStart ? uint32_t(p) : 0;
}
static bool intersects(uint32_t base, uint32_t p, uint32_t bytes) {
    return base && p < base + capacity && uint64_t(p) + bytes > base;
}
static Mode query(uint32_t p) {
    std::lock_guard<std::mutex> hold(gate);
    const auto base = candidate();
    if (!intersects(base, p, 1)) return cafe_memory::backed(p, 1) ? Writable : Invalid;
    const auto& slot = slots[(p - base) / page_size];
    return slot.mapped ? Writable : slot.allocation ? Reserved : Free;
}
static bool valid(uint32_t p, uint32_t n) {
    if (!cafe_memory::backed(p, n)) return false;
    std::lock_guard<std::mutex> hold(gate);
    const auto base = candidate();
    if (!intersects(base, p, n)) return true;
    const auto first = (std::max(p, base) - base) / page_size;
    const auto last = (std::min(p + n, base + capacity) - base - 1) / page_size;
    for (auto i = first; i <= last; ++i) if (!slots[i].mapped) return false;
    return true;
}
static void range(Cpu* c) {
    uint32_t base;
    {
        std::lock_guard<std::mutex> hold(gate);
        base = candidate();
    }
    const auto address = arg(c, 0), size = arg(c, 1);
    if ((address && !valid(address, 4)) || (size && !valid(size, 4))) return;
    cafe_memory::range(c, base, base ? capacity : 0);
}
static uint32_t translate(uint32_t p, bool physical_to_virtual) {
    std::lock_guard<std::mutex> hold(gate);
    const auto base = candidate();
    if (!intersects(base, p, 1)) return cafe_memory::backed(p, 1) ? p : 0;
    const auto number = (p - base) / page_size, offset = p % page_size;
    if (!physical_to_virtual)
        return slots[number].mapped ? base + slots[number].physical * page_size + offset : 0;
    for (uint32_t i = 0; i < page_count; ++i)
        if (slots[i].mapped && slots[i].physical == number) return base + i * page_size + offset;
    return 0;
}
static uint32_t allocate_locked(uint32_t address, uint32_t bytes, uint32_t align) {
    if (!bytes || bytes > capacity || (align & (align - 1))) return 0;
    align = std::max(align, page_size);
    const auto count = (bytes + page_size - 1) / page_size;
    const auto base = candidate();
    if (!base) return 0;
    for (uint32_t first = 0; first + count <= page_count; ++first) {
        const auto p = base + first * page_size;
        if ((address && p != address) || (p & (align - 1))) continue;
        uint32_t n = 0;
        while (n < count && !slots[first + n].allocation) ++n;
        if (n != count) continue;
        if (!start) {
            if (!mem::try_runtime_alloc(base, capacity, headroom)) return 0;
            start = base;
            for (uint32_t i = 0; i < page_count; ++i) slots[i].physical = i;
        }
        for (uint32_t i = first; i < first + count; ++i) slots[i].allocation = p;
        return p;
    }
    return 0;
}
static uint32_t allocate(uint32_t address, uint32_t bytes, uint32_t align) {
    std::lock_guard<std::mutex> hold(gate);
    return allocate_locked(address, bytes, align);
}
static void overlay_range(uint32_t address, uint32_t size, bool enable) {
    if ((address && ((address&3) || !valid(address,4))) ||
        (size && ((size&3) || !valid(size,4)))) return;
    std::lock_guard<std::mutex> hold(gate);
    if (enable && !overlay) {
        overlay = allocate_locked(0,overlay_size,page_size);
        // Slot ownership and mapping are published atomically. Use the
        // physical pages already backing these slots, including after swaps.
        if (overlay) for (auto& slot : slots)
            if (slot.allocation == overlay) slot.mapped = true;
    }
    if (address) st32(address,overlay);
    if (size) st32(size,overlay ? overlay_size : 0);
}
enum class Operation { Map, Unmap, Release };
static bool change(Operation operation, uint32_t p, uint32_t bytes, uint32_t physical = 0) {
    const bool map = operation == Operation::Map, release = operation == Operation::Release;
    if (!bytes || bytes > capacity || (p % page_size) || (!release && bytes % page_size)) return false;
    const auto count = (bytes + page_size - 1) / page_size;
    std::lock_guard<std::mutex> hold(gate);
    if (!start || p < start || p - start > capacity - count * page_size) return false;
    const auto first = (p - start) / page_size, limit = first + count;
    const auto owner = slots[first].allocation;
    if (!owner || owner == overlay || (release && (owner != p || (limit < page_count && slots[limit].allocation == owner))))
        return false;
    // Validate the entire operation before touching either metadata or data.
    for (auto i = first; i < limit; ++i)
        if (slots[i].allocation != owner || slots[i].mapped != (!map && !release)) return false;
    if (map) {
        if (physical < start || physical % page_size || physical - start > capacity - bytes) return false;
        const auto source = (physical - start) / page_size;
        for (auto& slot : slots)
            if (slot.mapped && slot.physical >= source && slot.physical < source + count) return false;
        for (auto i = first; i < limit; ++i) {
            const auto target = source + (i - first);
            if (slots[i].physical == target) continue;
            uint32_t other = 0;
            while (slots[other].physical != target) ++other; // Always a permutation of all pages.
            auto* dst = mem::ptr(start + i * page_size);
            std::swap_ranges(dst, dst + page_size, mem::ptr(start + other * page_size));
            std::swap(slots[i].physical, slots[other].physical);
        }
    }
    for (auto i = first; i < limit; ++i) {
        slots[i].mapped = map;
        if (release) slots[i].allocation = 0;
    }
    return true;
}
}
HLE(coreinit, OSGetOverlayArenaRange) { cafe_vm::overlay_range(arg(c,0),arg(c,1),false); }
HLE(coreinit, OSEnableOverlayArena) { cafe_vm::overlay_range(arg(c,1),arg(c,2),true); }
HLE(coreinit, OSIsEnabledOverlayArena) {
    std::lock_guard<std::mutex> hold(cafe_vm::gate);
    ret(c,cafe_vm::overlay!=0);
}
HLE(coreinit, OSDisableOverlayArena) {
    using namespace cafe_vm;
    std::lock_guard<std::mutex> hold(gate);
    if (!overlay) return;
    for (auto& slot : slots) if (slot.allocation==overlay) {
        slot.mapped=false;
        slot.allocation=0;
    }
    overlay=0;
}
HLE(coreinit, OSIsAddressValid) { ret(c, cafe_vm::valid(arg(c, 0), 1)); }
HLE(coreinit, __OSValidateAddressSpaceRange) { ret(c, cafe_vm::valid(arg(c, 1), arg(c, 2))); }
HLE(coreinit, OSQueryVirtAddr) { ret(c, cafe_vm::query(arg(c, 0))); }
HLE(coreinit, OSEffectiveToPhysical) { ret(c, cafe_vm::translate(arg(c, 0), false)); }
HLE(coreinit, __OSPhysicalToEffectiveCached) { ret(c, cafe_vm::translate(arg(c, 0), true)); }
HLE(coreinit, __OSPhysicalToEffectiveUncached) { ret(c, cafe_vm::translate(arg(c, 0), true)); }
HLE(coreinit, OSGetAvailPhysAddrRange) { cafe_vm::range(c); }
HLE(coreinit, OSGetMapVirtAddrRange) { cafe_vm::range(c); }
HLE(coreinit, OSAllocVirtAddr) { ret(c, cafe_vm::allocate(arg(c, 0), arg(c, 1), arg(c, 2))); }
HLE(coreinit, OSFreeVirtAddr) { ret(c, cafe_vm::change(cafe_vm::Operation::Release, arg(c, 0), arg(c, 1))); }
HLE(coreinit, OSMapMemory) {
    ret(c, arg(c, 3) == cafe_vm::Writable &&
           cafe_vm::change(cafe_vm::Operation::Map, arg(c, 0), arg(c, 2), arg(c, 1)));
}
HLE(coreinit, OSUnmapMemory) { ret(c, cafe_vm::change(cafe_vm::Operation::Unmap, arg(c, 0), arg(c, 1))); }
