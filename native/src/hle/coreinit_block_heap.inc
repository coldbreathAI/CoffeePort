// MEMBlockHeap layout follows wut/coreinit/memblockheap.h. Every descriptor
// lives in PPC memory, including the spare list supplied by the caller.
#include <unordered_map>
namespace cafe_block {
static std::unordered_map<uint32_t, std::pair<uint32_t, uint32_t>> ranges;
constexpr uint32_t tag = 0x424C4B48;  // BLKH
constexpr uint32_t headerSize = 0x80, trackingSize = 0x10, blockSize = 0x14;
constexpr uint32_t embedded = 0x50, first = 0x64, last = 0x68, spare = 0x6C, count = 0x70;
constexpr uint32_t zero = 1, debug = 2;

bool separate(uint32_t p, uint32_t size, uint32_t q, uint32_t length) {
    return uint64_t(p) + size <= q || uint64_t(q) + length <= p;
}

uint32_t magnitude(int32_t alignment) {
    uint32_t a = alignment < 0 ? 0u - uint32_t(alignment) : uint32_t(alignment);
    if (!a) return 4;
    return (a & (a - 1)) ? 0 : a;
}

// The heap limit is exclusive. A block stores the last byte it covers.
// Keep ranges half-open inside the allocator for exact fits at either end.
struct Block {
    uint32_t node, begin, end, prev, next;
    bool free;

    void write() const {
        st32(node, begin);
        st32(node + 4, end - 1);
        st32(node + 8, free);
        st32(node + 12, prev);
        st32(node + 16, next);
    }
};

struct Heap {
    uint32_t h, begin = 0, end = 0, flags = 0;

    bool valid_range() const {
        return cafe_sync::mapped(h, headerSize) && begin < end &&
               cafe_sync::mapped(begin, end - begin) && separate(h, headerSize, begin, end - begin);
    }

    bool outside(uint32_t p, uint32_t n) const {
        return cafe_sync::mapped(p, n) && separate(h, headerSize, p, n) &&
               separate(begin, end - begin, p, n);
    }

    bool valid_node(uint32_t p) const {
        return p == h + embedded || outside(p, blockSize);
    }

    bool valid_spare_head(uint32_t p, uint32_t n) const {
        if (!n) return !p;
        return n <= UINT32_MAX / blockSize && valid_node(p) && !ld32(p);
    }

    bool open() {
        if (!cafe_sync::mapped(h, headerSize) || ld32(h) != tag) return false;
        begin = ld32(h + 0x18);
        end = ld32(h + 0x1C);
        flags = ld32(h + 0x30);
        return valid_range() && valid_node(ld32(h + first)) && valid_node(ld32(h + last)) &&
               valid_spare_head(ld32(h + spare), ld32(h + count));
    }

    // Check both links before using either as a write target. Strictly
    // adjacent, nonempty ranges also prevent cycles during a search.
    bool read(uint32_t p, Block& b) const {
        if (!valid_node(p)) return false;
        b = {p, ld32(p), ld32(p + 4) + 1, ld32(p + 12), ld32(p + 16), ld32(p + 8) != 0};
        if (b.begin < begin || b.begin >= b.end || b.end > end) return false;
        if ((b.prev && !separate(p, blockSize, b.prev, blockSize)) ||
            (b.next && !separate(p, blockSize, b.next, blockSize))) return false;
        if (b.prev) {
            if (!valid_node(b.prev) || ld32(b.prev + 16) != p || ld32(b.prev + 4) != b.begin - 1)
                return false;
        } else if (p != ld32(h + first) || b.begin != begin) return false;
        if (b.next) {
            if (!valid_node(b.next) || ld32(b.next + 12) != p || ld32(b.next) != b.end)
                return false;
        } else if (p != ld32(h + last) || b.end != end) return false;
        return true;
    }

    // Each external node has either a tracking header or a previous node
    // immediately before it. Protect both when checking for overlapping areas.
    bool disjoint(uint32_t p, uint32_t area, uint32_t bytes) const {
        return separate(p - trackingSize, trackingSize + blockSize, area, bytes);
    }

    bool can_add(uint32_t area, uint32_t bytes) const {
        if (bytes < trackingSize + blockSize || !outside(area, bytes)) return false;
        for (uint32_t p = ld32(h + first); p;) {
            Block b;
            if (!read(p, b) || !disjoint(p, area, bytes)) return false;
            p = b.next;
        }
        uint32_t left = ld32(h + count), p = ld32(h + spare);
        uint32_t slow = p;
        for (uint32_t i = 0; i < left; ++i) {
            if (!valid_spare_head(p, left - i) || !disjoint(p, area, bytes)) return false;
            p = ld32(p + 16);
            if (i & 1) {
                if (!valid_node(slow)) return false;
                slow = ld32(slow + 16);
            }
            if (p && p == slow) return false;
        }
        return !p && (bytes - trackingSize) / blockSize <= UINT32_MAX / blockSize - left;
    }

    void add(uint32_t area, uint32_t bytes) const {
        const uint32_t n = (bytes - trackingSize) / blockSize, head = area + trackingSize;
        const uint32_t old = ld32(h + spare);
        memset(mem::ptr(area), 0, trackingSize + n * blockSize);
        st32(area + 8, head);
        st32(area + 12, n);
        for (uint32_t i = 0, p = head; i < n; ++i, p += blockSize)
            st32(p + 16, i + 1 == n ? old : p + blockSize);
        st32(h + spare, head);
        st32(h + count, ld32(h + count) + n);
    }

    uint32_t init(uint32_t area, uint32_t bytes) const {
        if (!valid_range()) return 0;
        const bool extra = area && bytes;
        if (extra && (bytes < trackingSize + blockSize || !outside(area, bytes))) return 0;
        memset(mem::ptr(h), 0, headerSize);
        st32(h, tag);
        st16(h + 0x16, 4);  // offset of MEMHeapHeader.link in the child heap list
        st32(h + 0x18, begin);
        st32(h + 0x1C, end);
        st32(h + 0x30, flags);
        st32(h + 0x48, h + embedded);
        st32(h + 0x4C, 1);
        Block{h + embedded, begin, end, 0, 0, true}.write();
        st32(h + first, h + embedded);
        st32(h + last, h + embedded);
        if (extra) add(area, bytes);
        if (flags & debug) memset(mem::ptr(begin), 0xC3, end - begin);
        return h;
    }

    void link(const Block& b) const {
        b.write();
        st32(b.prev ? b.prev + 16 : h + first, b.node);
        st32(b.next ? b.next + 12 : h + last, b.node);
    }

    // Reserve all descriptors before making any change. An exact fit uses
    // no spare, while a hole on both sides needs two.
    uint32_t split(Block b, uint32_t addr, uint32_t limit) const {
        const bool prefix = addr != b.begin, suffix = limit != b.end;
        const uint32_t needed = uint32_t(prefix) + uint32_t(suffix);
        uint32_t p = ld32(h + spare), left = ld32(h + count);
        if (needed > left) return 0;
        uint32_t nodes[2]{};
        for (uint32_t i = 0; i < needed; ++i) {
            if (!valid_spare_head(p, left)) return 0;
            nodes[i] = p;
            p = ld32(p + 16);
            --left;
            if (p && (p == nodes[0] || p == nodes[1])) return 0;
        }
        if (!valid_spare_head(p, left)) return 0;
        st32(h + spare, p);
        st32(h + count, left);
        if (prefix) {
            link({nodes[0], b.begin, addr, b.prev, b.node, true});
            b.prev = nodes[0];
        }
        if (suffix) {
            link({nodes[needed - 1], limit, b.end, b.node, b.next, true});
            b.next = nodes[needed - 1];
        }
        b.begin = addr;
        b.end = limit;
        b.free = false;
        b.write();
        if (flags & (zero | debug))
            memset(mem::ptr(addr), (flags & zero) ? 0 : 0xF3, limit - addr);
        return addr;
    }

    uint32_t allocate(uint32_t size, int32_t alignment, uint32_t fixed = 0) const {
        const uint32_t a = magnitude(alignment);
        if (!a || !size || size > end - begin) return 0;
        const bool high = alignment < 0;
        for (uint32_t p = ld32(h + (high ? last : first)); p;) {
            Block b;
            if (!read(p, b)) return 0;
            p = high ? b.prev : b.next;
            if (!b.free || size > b.end - b.begin) continue;
            uint32_t addr = fixed;
            if (!addr) addr = (high ? b.end - size : b.begin + a - 1) & ~(a - 1);
            if (addr >= b.begin && addr <= b.end - size) return split(b, addr, addr + size);
        }
        return 0;
    }

    void recycle(uint32_t p) const {
        memset(mem::ptr(p), 0, blockSize);
        st32(p + 16, ld32(h + spare));
        st32(h + spare, p);
        st32(h + count, ld32(h + count) + 1);
    }

    void release(uint32_t addr) const {
        if (addr < begin || addr >= end) return;
        for (uint32_t p = ld32(h + first); p;) {
            Block b, before, after;
            if (!read(p, b) || addr < b.begin) return;
            p = b.next;
            if (addr != b.begin) continue;
            if (b.free || (b.prev && !read(b.prev, before)) || (b.next && !read(b.next, after))) return;
            if (flags & debug) memset(mem::ptr(addr), 0xD3, b.end - addr);
            b.free = true;
            if (b.prev && before.free) {
                recycle(b.node);
                b.node = before.node;
                b.begin = before.begin;
                b.prev = before.prev;
            }
            if (b.next && after.free) {
                recycle(after.node);
                b.end = after.end;
                b.next = after.next;
            }
            link(b);
            return;
        }
    }

    uint32_t free_space(bool total, int32_t alignment = 1) const {
        const uint32_t a = magnitude(alignment);
        if (!a) return 0;
        uint32_t result = 0;
        for (uint32_t p = ld32(h + first); p;) {
            Block b;
            if (!read(p, b)) return 0;
            p = b.next;
            if (!b.free) continue;
            if (total) result += b.end - b.begin;
            else {
                const uint32_t addr = (b.begin + a - 1) & ~(a - 1);
                if (addr >= b.begin && addr < b.end) result = std::max(result, b.end - addr);
            }
        }
        return result;
    }
};
}  // namespace cafe_block

HLE(coreinit, MEMInitBlockHeap) {
    std::lock_guard<std::mutex> lk(g_mem_mutex);
    cafe_block::Heap heap{arg(c, 0), arg(c, 1), arg(c, 2), arg(c, 5)};
    const uint32_t h = heap.init(arg(c, 3), arg(c, 4));
    if (h) cafe_block::ranges[h] = {heap.begin, heap.end};
    ret(c, h);
}

HLE(coreinit, MEMAddBlockHeapTracking) {
    std::lock_guard<std::mutex> lk(g_mem_mutex);
    cafe_block::Heap heap{arg(c, 0)};
    const uint32_t area = arg(c, 1), bytes = arg(c, 2);
    if (!heap.open() || !heap.can_add(area, bytes)) { ret(c, uint32_t(-4)); return; }
    heap.add(area, bytes);
    ret(c, 0);
}

HLE(coreinit, MEMAllocFromBlockHeapEx) {
    std::lock_guard<std::mutex> lk(g_mem_mutex);
    cafe_block::Heap heap{arg(c, 0)};
    ret(c, heap.open() ? heap.allocate(arg(c, 1), int32_t(arg(c, 2))) : 0);
}

HLE(coreinit, MEMAllocFromBlockHeapAt) {
    std::lock_guard<std::mutex> lk(g_mem_mutex);
    cafe_block::Heap heap{arg(c, 0)};
    ret(c, arg(c, 1) && heap.open() ? heap.allocate(arg(c, 2), 1, arg(c, 1)) : 0);
}

HLE(coreinit, MEMFreeToBlockHeap) {
    std::lock_guard<std::mutex> lk(g_mem_mutex);
    cafe_block::Heap heap{arg(c, 0)};
    if (heap.open()) heap.release(arg(c, 1));
}

HLE(coreinit, MEMGetTrackingLeftInBlockHeap) {
    std::lock_guard<std::mutex> lk(g_mem_mutex);
    cafe_block::Heap heap{arg(c, 0)};
    ret(c, heap.open() ? ld32(heap.h + cafe_block::count) : 0);
}

HLE(coreinit, MEMGetTotalFreeSizeForBlockHeap) {
    std::lock_guard<std::mutex> lk(g_mem_mutex);
    cafe_block::Heap heap{arg(c, 0)};
    ret(c, heap.open() ? heap.free_space(true) : 0);
}

HLE(coreinit, MEMGetAllocatableSizeForBlockHeapEx) {
    std::lock_guard<std::mutex> lk(g_mem_mutex);
    cafe_block::Heap heap{arg(c, 0)};
    ret(c, heap.open() ? heap.free_space(false, int32_t(arg(c, 1))) : 0);
}

HLE(coreinit, MEMDestroyBlockHeap) {
    std::lock_guard<std::mutex> lk(g_mem_mutex);
    cafe_block::Heap heap{arg(c, 0)};
    if (!heap.open()) { ret(c, 0); return; }
    memset(mem::ptr(heap.h), 0, cafe_block::headerSize);
    cafe_block::ranges.erase(heap.h);
    ret(c, heap.h);
}
