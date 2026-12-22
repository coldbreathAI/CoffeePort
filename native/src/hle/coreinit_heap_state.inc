// Heap queries share the allocator lock. Guest callbacks run after releasing
// it and may free the block being visited or destroy the heap altogether.
namespace cafe_heap {
static std::unordered_map<uint32_t, uint32_t> users;
static ExpHeap* expanded(uint32_t h) {
    auto it = g_exp.find(h);
    return it != g_exp.end() && ld32(h) == 0x45585048 ? it->second : nullptr;
}
static FrmHeap* frame(uint32_t h) {
    auto it = g_frm.find(h);
    return it != g_frm.end() && ld32(h) == 0x46524d48 ? it->second : nullptr;
}
static uint32_t owner(uint32_t address, uint32_t exclude = 0) {
    uint32_t result = 0, span = UINT32_MAX;
    auto visit = [&](uint32_t h, uint32_t start, uint32_t end, uint32_t tag) {
        if (h != exclude && address >= start && address < end && end - start < span && ld32(h) == tag) {
            result = h;
            span = end - start;
        }
    };
    for (auto [h, p] : g_exp) visit(h, p->start, p->end, 0x45585048);
    for (auto [h, p] : g_frm) visit(h, p->start, p->end, 0x46524d48);
    for (auto& [h, p] : cafe_unit::pools) visit(h, p.begin, p.end, cafe_unit::tag);
    for (auto [h, p] : cafe_block::ranges) visit(h, p.first, p.second, cafe_block::tag);
    for (auto [h, end] : users) visit(h, h + 0x40, end, 0x55535248);
    return result;
}

static bool check_exp(uint32_t h, ExpHeap& e) {
    if (ld32(h + 0x18) != e.start || ld32(h + 0x1c) != e.end || e.start > e.end) return false;
    auto ranges = e.free;
    for (auto [p, info] : e.blocks)
        if (p != info.first || !ranges.emplace(p, info.second).second) return false;
    uint32_t cursor = e.start;
    for (auto [p, size] : ranges) {
        if (p != cursor || !size || size > e.end - p) return false;
        cursor += size;
    }
    return cursor == e.end;
}
static bool check(uint32_t h) {
    if (auto* e = expanded(h)) return check_exp(h, *e);
    if (auto* f = frame(h))
        return f->start <= f->head && f->head <= f->tail && f->tail <= f->end &&
               ld32(h + 0x18) == f->start && ld32(h + 0x1c) == f->end &&
               ld32(h + 0x40) == f->head && ld32(h + 0x44) == f->tail;
    if (auto* pool = cafe_unit::find(h)) {
        auto remaining = pool->count;
        for (auto p = ld32(h + 0x40); p; p = ld32(p))
            if (!remaining-- || !pool->free_block(p)) return false;
        return remaining == 0;
    }
    if (cafe_block::ranges.count(h)) {
        cafe_block::Heap heap{h};
        if (!heap.open()) return false;
        for (uint32_t p = ld32(h + cafe_block::first); p;) {
            cafe_block::Block b;
            if (!heap.read(p, b)) return false;
            p = b.next;
        }
        return true;
    }
    auto it = users.find(h);
    return it != users.end() && ld32(h) == 0x55535248 && ld32(h + 0x18) == h + 0x40 &&
           ld32(h + 0x1c) == it->second;
}
static void setting(Cpu* c, bool mode, bool write) {
    std::lock_guard<std::mutex> hold(g_mem_mutex);
    auto* e = expanded(arg(c, 0));
    if (!e) { ret(c, 0); return; }
    auto& value = mode ? e->mode : e->group;
    const auto previous = value;
    if (write && (!mode || arg(c, 1) <= 1)) value = uint16_t(arg(c, 1));
    ret(c, previous);
}
static uint32_t block_info(uint32_t p, bool size) {
    std::lock_guard<std::mutex> hold(g_mem_mutex);
    for (const auto& [h, e] : g_exp) {
        const auto it = e->blocks.find(p);
        if (it == e->blocks.end()) continue;
        if (size) return it->second.second;
        auto attr = e->attrs.find(p);
        return attr == e->attrs.end() ? 0 : attr->second;
    }
    return 0;
}
static uint32_t rounded(uint32_t n) {
    return n > UINT32_MAX - 3 ? 0 : std::max(4u, (n + 3) & ~3u);
}
static uint32_t resize(uint32_t h, uint32_t p, uint32_t n) {
    auto* e = expanded(h);
    if (!e || !n) return 0;
    auto block = e->blocks.find(p);
    if (block == e->blocks.end() || n > e->end - p) return 0;
    auto& old = block->second.second;
    if (n > old) {
        auto next = e->free.find(p + old);
        if (next == e->free.end() || next->second < n - old) return 0;
        const auto left = next->second - (n - old);
        e->free.erase(next);
        if (left) e->free.emplace(p + n, left);
        fill_block(p + old, n - old, e->flags, 1);
    } else if (n < old) {
        fill_block(p + n, old - n, e->flags, 2);
        e->recycle(p + n, old - n);
    }
    old = n;
    return n;
}
}

HLE(coreinit, MEMGetFillValForHeap) {
    std::lock_guard<std::mutex> hold(g_mem_mutex);
    ret(c, arg(c, 0) < 3 ? heap_fill[arg(c, 0)] : 0);
}
HLE(coreinit, MEMSetFillValForHeap) {
    std::lock_guard<std::mutex> hold(g_mem_mutex);
    if (arg(c, 0) < 3) heap_fill[arg(c, 0)] = arg(c, 1);
}
HLE(coreinit, MEMCreateUserHeapHandle) {
    const auto h = arg(c, 0), size = arg(c, 1);
    if (size <= 0x40 || !cafe_sync::mapped(h, size)) { ret(c, 0); return; }
    std::lock_guard<std::mutex> hold(g_mem_mutex);
    memset(mem::ptr(h), 0, 0x40);
    st32(h, 0x55535248);
    st16(h + 0x16, 4);
    st32(h + 0x18, h + 0x40);
    st32(h + 0x1c, h + size);
    cafe_heap::users[h] = h + size;
    ret(c, h);
}
HLE(coreinit, MEMFindContainHeap) {
    std::lock_guard<std::mutex> hold(g_mem_mutex);
    ret(c, cafe_heap::owner(arg(c, 0)));
}
HLE(coreinit, MEMFindParentHeap) {
    std::lock_guard<std::mutex> hold(g_mem_mutex);
    ret(c, cafe_heap::owner(arg(c, 0), arg(c, 0)));
}
HLE(coreinit, MEMCheckHeap) {
    std::lock_guard<std::mutex> hold(g_mem_mutex);
    ret(c, cafe_heap::check(arg(c, 0)));
}
HLE(coreinit, MEMDumpHeap) {
    std::lock_guard<std::mutex> hold(g_mem_mutex);
    const auto h = arg(c, 0);
    if (!cafe_heap::check(h)) { LOG("[mem] invalid heap %08X", h); return; }
    LOG("[mem] heap=%08X type=%08X start=%08X end=%08X flags=%08X", h, ld32(h),
        ld32(h + 0x18), ld32(h + 0x1c), ld32(h + 0x30));
}
HLE(coreinit, MEMCheckExpHeap) {
    std::lock_guard<std::mutex> hold(g_mem_mutex);
    const auto h = arg(c, 0);
    auto* e = cafe_heap::expanded(h);
    const bool ok = e && cafe_heap::check_exp(h, *e);
    if (!ok && (arg(c, 1) & 1)) LOG("[mem] invalid exp heap %08X", h);
    ret(c, ok);
}
HLE(coreinit, MEMCheckForMBlockExpHeap) {
    std::lock_guard<std::mutex> hold(g_mem_mutex);
    const auto block = arg(c, 0), heap = arg(c, 1);
    auto* e = cafe_heap::expanded(heap);
    const bool valid = e && e->blocks.count(block) && cafe_heap::check_exp(heap, *e);
    if (!valid && (arg(c, 2) & 1)) LOG("[mem] invalid block %08X in heap %08X", block, heap);
    ret(c, valid);
}
HLE(coreinit, MEMGetAllocModeForExpHeap) { cafe_heap::setting(c, true, false); }
HLE(coreinit, MEMSetAllocModeForExpHeap) { cafe_heap::setting(c, true, true); }
HLE(coreinit, MEMGetGroupIDForExpHeap) { cafe_heap::setting(c, false, false); }
HLE(coreinit, MEMSetGroupIDForExpHeap) { cafe_heap::setting(c, false, true); }
HLE(coreinit, MEMGetGroupIDForMBlockExpHeap) { ret(c, cafe_heap::block_info(arg(c, 0), false) & 0xffff); }
HLE(coreinit, MEMGetAllocDirForMBlockExpHeap) { ret(c, cafe_heap::block_info(arg(c, 0), false) >> 16); }
HLE(coreinit, MEMGetSizeForMBlockExpHeap) { ret(c, cafe_heap::block_info(arg(c, 0), true)); }
HLE(coreinit, MEMResizeForMBlockExpHeap) {
    std::lock_guard<std::mutex> hold(g_mem_mutex);
    ret(c, cafe_heap::resize(arg(c, 0), arg(c, 1), cafe_heap::rounded(arg(c, 2))));
}
HLE(coreinit, MEMVisitAllocatedForExpHeap) {
    const auto h = arg(c, 0), fn = arg(c, 1), context = arg(c, 2);
    if (!fn || (fn & 3) || !dispatch::lookup(fn)) return;
    std::vector<uint32_t> snapshot;
    {
        std::lock_guard<std::mutex> hold(g_mem_mutex);
        auto* e = cafe_heap::expanded(h);
        if (!e) return;
        for (auto& pair : e->blocks) snapshot.push_back(pair.first);
    }
    std::sort(snapshot.begin(), snapshot.end());
    for (auto p : snapshot) {
        {
            std::lock_guard<std::mutex> hold(g_mem_mutex);
            auto* e = cafe_heap::expanded(h);
            if (!e || !e->blocks.count(p)) continue;
        }
        guest_call(c, fn, {p, h, context});
    }
}
HLE(coreinit, MEMAdjustExpHeap) {
    std::lock_guard<std::mutex> hold(g_mem_mutex);
    const auto h = arg(c, 0);
    auto* e = cafe_heap::expanded(h);
    if (!e || e->free.empty()) { ret(c, 0); return; }
    auto it = std::prev(e->free.end());
    if (it->first + it->second != e->end) { ret(c, 0); return; }
    e->end = it->first;
    e->free.erase(it);
    st32(h + 0x1c, e->end);
    ret(c, e->end - h);
}
HLE(coreinit, MEMRecordStateForFrmHeap) {
    std::lock_guard<std::mutex> hold(g_mem_mutex);
    const auto h = arg(c, 0);
    auto* f = cafe_heap::frame(h);
    if (!f) { ret(c, 0); return; }
    const auto record = (f->head + 3) & ~3u;
    if (record > f->tail || f->tail - record < 16) { ret(c, 0); return; }
    st32(record, arg(c, 1));
    st32(record + 4, f->head);
    st32(record + 8, f->tail);
    st32(record + 12, ld32(h + 0x48));
    st32(h + 0x48, record);
    f->head = record + 16;
    sync_frame(h, *f);
    ret(c, 1);
}
HLE(coreinit, MEMFreeByStateToFrmHeap) {
    std::lock_guard<std::mutex> hold(g_mem_mutex);
    const auto h = arg(c, 0), tag = arg(c, 1);
    auto* f = cafe_heap::frame(h);
    if (!f) { ret(c, 0); return; }
    uint32_t limit = f->head;
    for (auto p = ld32(h + 0x48); p; p = ld32(p + 12)) {
        if ((p & 3) || p < f->start || p > limit || limit - p < 16) break;
        limit = p;
        if (tag && ld32(p) != tag) continue;
        const auto head = ld32(p + 4), tail = ld32(p + 8), prev = ld32(p + 12);
        if (head < f->start || head > p || tail < f->tail || tail > f->end ||
            (prev && (prev < f->start || prev + uint64_t(16) > head))) break;
        st32(h + 0x48, prev);
        f->head = head;
        f->tail = tail;
        sync_frame(h, *f);
        ret(c, 1);
        return;
    }
    ret(c, 0);
}
HLE(coreinit, MEMAdjustFrmHeap) {
    std::lock_guard<std::mutex> hold(g_mem_mutex);
    const auto h = arg(c, 0);
    auto* f = cafe_heap::frame(h);
    if (!f || f->tail != f->end) { ret(c, 0); return; }
    f->end = f->tail = f->head;
    st32(h + 0x1c, f->end);
    sync_frame(h, *f);
    ret(c, f->end - h);
}
HLE(coreinit, MEMResizeForMBlockFrmHeap) {
    std::lock_guard<std::mutex> hold(g_mem_mutex);
    const auto h = arg(c, 0), p = arg(c, 1), size = cafe_heap::rounded(arg(c, 2));
    auto* f = cafe_heap::frame(h);
    if (!f || !size || p < f->start || p >= f->head || size > f->tail - p ||
        (ld32(h + 0x48) && uint64_t(ld32(h + 0x48)) + 16 > p)) { ret(c, 0); return; }
    if (p + size > f->head) fill_block(f->head, p + size - f->head, ld32(h + 0x30), 1);
    f->head = p + size;
    sync_frame(h, *f);
    ret(c, size);
}
