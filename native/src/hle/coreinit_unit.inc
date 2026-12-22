// MEMUnitHeap has a guest-visible LIFO free list. Keep a compact ownership
// bitmap as well, so double frees and forged links cannot return a live block.
namespace cafe_unit {
constexpr uint32_t header = 0x48, tag = 0x554e5448;
struct Pool {
    uint32_t begin, end, stride, count, flags;
    std::vector<bool> live;
    bool valid(uint32_t p) const {
        return p >= begin && p < end && (p - begin) % stride == 0;
    }
    bool free_block(uint32_t p) const {
        return valid(p) && !live[(p - begin) / stride];
    }
};
static std::unordered_map<uint32_t, Pool> pools;

static uint32_t stride(uint32_t bytes, uint32_t a) {
    if (!a || !bytes || bytes > UINT32_MAX - (a - 1)) return 0;
    return (bytes + a - 1) & ~(a - 1);
}
static uint32_t create(uint32_t base, uint32_t bytes, uint32_t block, uint32_t a, uint16_t flags) {
    const auto step = stride(block, a);
    if (!step || bytes <= header || !cafe_sync::mapped(base, bytes)) return 0;
    const uint32_t h = (base + 3) & ~3u;
    const uint32_t begin = (h + header + a - 1) & ~(a - 1);
    const uint32_t limit = (base + bytes) & ~3u;
    if (begin < h + header || begin >= limit || limit - begin < step) return 0;
    const uint32_t count = (limit - begin) / step, end = begin + count * step;
    pools.insert_or_assign(h, Pool{begin, end, step, count, flags, std::vector<bool>(count)});
    std::memset(mem::ptr(h), 0, header);
    st32(h, tag);
    st16(h + 0x16, 4);
    st32(h + 0x18, begin);
    st32(h + 0x1c, end);
    st32(h + 0x30, flags);
    st32(h + 0x40, begin);
    st32(h + 0x44, step);
    fill_block(begin, end - begin, flags, 0);
    for (uint32_t p = begin; p < end; p += step) st32(p, p + step < end ? p + step : 0);
    return h;
}
static Pool* find(uint32_t h) {
    auto it = pools.find(h);
    if (it == pools.end() || ld32(h) != tag) return nullptr;
    auto& pool = it->second;
    if (ld32(h + 0x18) != pool.begin || ld32(h + 0x1c) != pool.end ||
        ld32(h + 0x44) != pool.stride) return nullptr;
    return &pool;
}
static uint32_t alloc(uint32_t h, uint32_t requested = 0) {
    std::lock_guard<std::mutex> hold(g_mem_mutex);
    auto* pool = find(h);
    if (!pool || !pool->count || requested > pool->stride) return 0;
    const auto p = ld32(h + 0x40);
    if (!pool->free_block(p)) return 0;
    const auto next = ld32(p);
    if (next == p || (pool->count == 1 ? next != 0 : !pool->free_block(next))) return 0;
    st32(h + 0x40, next);
    pool->live[(p - pool->begin) / pool->stride] = true;
    --pool->count;
    fill_block(p, pool->stride, pool->flags, 1);
    return p;
}
static void release(uint32_t h, uint32_t p) {
    std::lock_guard<std::mutex> hold(g_mem_mutex);
    auto* pool = find(h);
    if (!pool || !pool->valid(p) || pool->free_block(p)) return;
    const auto head = ld32(h + 0x40);
    if (pool->count ? !pool->free_block(head) : head != 0) return;
    fill_block(p, pool->stride, pool->flags, 2);
    st32(p, head);
    st32(h + 0x40, p);
    pool->live[(p - pool->begin) / pool->stride] = false;
    ++pool->count;
}
}
HLE(coreinit, MEMCalcHeapSizeForUnitHeap) {
    const auto a = alignment(int32_t(arg(c, 2))), step = cafe_unit::stride(arg(c, 0), a);
    const uint64_t bytes = cafe_unit::header + uint64_t(a) - 4 + uint64_t(step) * arg(c, 1);
    ret(c, step && arg(c, 1) && bytes <= UINT32_MAX ? uint32_t(bytes) : 0);
}
HLE(coreinit, MEMCreateUnitHeapEx) {
    std::lock_guard<std::mutex> hold(g_mem_mutex);
    ret(c, cafe_unit::create(arg(c, 0), arg(c, 1), arg(c, 2), alignment(int32_t(arg(c, 3))),
                             uint16_t(arg(c, 4))));
}
HLE(coreinit, MEMDestroyUnitHeap) {
    const auto h = arg(c, 0);
    std::lock_guard<std::mutex> hold(g_mem_mutex);
    if (!cafe_unit::pools.erase(h)) { ret(c, 0); return; }
    if (ld32(h) == cafe_unit::tag) std::memset(mem::ptr(h), 0, cafe_unit::header);
    ret(c, h);
}
HLE(coreinit, MEMCountFreeBlockForUnitHeap) {
    std::lock_guard<std::mutex> hold(g_mem_mutex);
    const auto* pool = cafe_unit::find(arg(c, 0));
    ret(c, pool ? pool->count : 0);
}
HLE(coreinit, MEMAllocFromUnitHeap) { ret(c, cafe_unit::alloc(arg(c, 0))); }
HLE(coreinit, MEMFreeToUnitHeap) { cafe_unit::release(arg(c, 0), arg(c, 1)); }

// Direct MEMAllocFromAllocator and guest function-pointer calls use the
// same callbacks. No host addresses are exposed to the guest.
namespace cafe_allocator {
enum class Kind { Default, Unit, Frame, Block };
template<Kind K> static void allocate(Cpu* c) {
    const uint32_t a = arg(c, 0), size = arg(c, 1);
    if (!cafe_sync::mapped(a, 16)) { ret(c, 0); return; }
    const auto heap = ld32(a + 4);
    const int32_t align = int32_t(ld32(a + 8));
    if constexpr (K == Kind::Unit) ret(c, cafe_unit::alloc(heap, size));
    if constexpr (K == Kind::Default) ret(c, mem_default_alloc(size, 0x40));
    if constexpr (K == Kind::Frame) ret(c, frm_alloc(heap, size, align));
    if constexpr (K == Kind::Block) {
        std::lock_guard<std::mutex> hold(g_mem_mutex);
        cafe_block::Heap block{heap};
        ret(c, block.open() ? block.allocate(size, align) : 0);
    }
}
template<Kind K> static void release(Cpu* c) {
    const uint32_t a = arg(c, 0), p = arg(c, 1);
    if (!p || !cafe_sync::mapped(a, 16)) return;
    const auto heap = ld32(a + 4);
    if constexpr (K == Kind::Unit) cafe_unit::release(heap, p);
    if constexpr (K == Kind::Default) mem_default_free(p);
    // Frame heaps release a whole end via MEMFreeToFrmHeap.
    if constexpr (K == Kind::Block) {
        std::lock_guard<std::mutex> hold(g_mem_mutex);
        cafe_block::Heap block{heap};
        if (block.open()) block.release(p);
    }
}
template<Kind K> static void init(Cpu* c) {
    const auto a = arg(c, 0);
    if (!cafe_sync::mapped(a, 16)) return;
    static const uint32_t table = [] {
        const auto addr = mem::runtime_alloc(8, 4);
        st32(addr, dispatch::register_host(allocate<K>, "MEMAllocatorAlloc"));
        st32(addr + 4, dispatch::register_host(release<K>, "MEMAllocatorFree"));
        return addr;
    }();
    st32(a, table);
    st32(a + 4, K == Kind::Default ? cafe_startup::base.get(1) : arg(c, 1));
    st32(a + 8, K == Kind::Frame || K == Kind::Block ? arg(c, 2) : 0);
    st32(a + 12, 0);
}
}
HLE(coreinit, MEMInitAllocatorForDefaultHeap) { cafe_allocator::init<cafe_allocator::Kind::Default>(c); }
HLE(coreinit, MEMInitAllocatorForUnitHeap) { cafe_allocator::init<cafe_allocator::Kind::Unit>(c); }
HLE(coreinit, MEMInitAllocatorForFrmHeap) { cafe_allocator::init<cafe_allocator::Kind::Frame>(c); }
HLE(coreinit, MEMInitAllocatorForBlockHeap) { cafe_allocator::init<cafe_allocator::Kind::Block>(c); }
