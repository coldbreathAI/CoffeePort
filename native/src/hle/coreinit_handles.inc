// Cafe OSHandleTable. One 512-entry page is inline. Additional pages are
// allocated from the guest heap on demand. Only the runtime's own page
// allocations can be freed; a guest pointer is never passed through blindly.
namespace cafe_handles {
constexpr uint32_t bad_arg = 0xbad50002, bad_handle = 0xbad50004;
constexpr uint32_t full = 0xbad50005, damaged = 0xbad50006;
constexpr uint32_t size = 0x2820, inline_page = 0x80c, page_size = 0x2000;
static std::mutex gate;
static uint32_t generation;
static std::map<std::pair<uint32_t, uint32_t>, uint32_t> extra;
static bool valid(uint32_t p) {
    return cafe_sync::mapped(p, size) && ld32(p + 0x40c) == p + inline_page;
}
static bool output(uint32_t p, uint32_t out) {
    return cafe_sync::mapped(out, 4) && (out + 4 <= p || out >= p + size);
}
static uint32_t page(uint32_t p, uint32_t i) {
    if (!i) return p + inline_page;
    auto it = extra.find({p, i});
    return it != extra.end() && it->second == ld32(p + 0x40c + 4*i) ? it->second : 0;
}
static uint32_t allocate(uint32_t p, uint32_t a, uint32_t b, uint32_t out) {
    std::lock_guard<std::mutex> hold(gate);
    if (!valid(p) || !output(p, out)) return bad_arg;
    for (uint32_t i = 0; i < 256; ++i) {
        const uint32_t count = p + 12 + 4*i, ptr = p + 0x40c + 4*i;
        uint32_t base = page(p, i);
        if (!base) {
            if (ld32(ptr) || ld32(count) || extra.count({p, i})) return damaged;
            base = mem_default_alloc(page_size, 16);
            if (!base) return full;
            memset(mem::ptr(base), 0, page_size);
            extra.emplace(std::make_pair(p, i), base);
            st32(ptr, base);
            st32(count, 512);
        }
        const auto free = ld32(count);
        if (!free) continue;
        if (free > 512) return damaged;
        for (uint32_t j = 0; j < 512; ++j) {
            const auto entry = base + j*16;
            if (ld32(entry)) continue;
            // Low 17 bits select the one-based slot. Change the upper bits
            // on reuse so that a released handle cannot immediately alias it.
            generation = generation % 0x7fff + 1;
            const uint32_t id = generation << 17 | ((i*512 + j + 1) & 0x1ffff);
            st32(p + 8, generation);
            st32(entry, id);
            st32(entry + 4, a);
            st32(entry + 8, b);
            st32(entry + 12, 1);
            st32(count, free - 1);
            st32(out, id);
            return 0;
        }
        return damaged;
    }
    return full;
}
static uint32_t reference(uint32_t p, uint32_t id, uint32_t a, uint32_t b, bool drop) {
    std::lock_guard<std::mutex> hold(gate);
    if (!id || !valid(p) || (a && !output(p, a)) || (b && !output(p, b))) return bad_arg;
    const uint32_t index = (id - 1) & 0x1ffff, i = index >> 9;
    const auto base = page(p, i), entry = base + (index & 511)*16;
    if (!base || ld32(entry) != id) return bad_handle;
    const auto n = ld32(entry + 12), count = p + 12 + 4*i;
    if (!n || (!drop && n == UINT32_MAX) || ld32(count) >= 512) return damaged;
    if (!drop) {
        st32(entry + 12, n + 1);
        if (a) st32(a, ld32(entry + 4));
        if (b) st32(b, ld32(entry + 8));
    } else {
        st32(entry + 12, n - 1);
        if (n == 1) {
            memset(mem::ptr(entry), 0, 16);
            st32(count, ld32(count) + 1);
            if (i && ld32(count) == 512) {
                extra.erase({p, i});
                st32(p + 0x40c + 4*i, 0);
                st32(count, 0);
                mem_default_free(base);
            }
        }
        if (a) st32(a, n - 1);
    }
    return 0;
}
}
HLE(coreinit, OSHandle_InitTable) {
    const auto p = arg(c, 0);
    if (!cafe_sync::mapped(p, cafe_handles::size)) { ret(c, cafe_handles::bad_arg); return; }
    std::lock_guard<std::mutex> hold(cafe_handles::gate);
    auto& pages = cafe_handles::extra;
    auto it = pages.lower_bound({p, 0});
    while (it != pages.end() && it->first.first == p) {
        mem_default_free(it->second);
        it = pages.erase(it);
    }
    memset(mem::ptr(p), 0, cafe_handles::size);
    st32(p + 0x40c, p + cafe_handles::inline_page);
    st32(p + 12, 512);
    ret(c, 0);
}
HLE(coreinit, OSHandle_Alloc) {
    ret(c, cafe_handles::allocate(arg(c, 0), arg(c, 1), arg(c, 2), arg(c, 3)));
}
HLE(coreinit, OSHandle_TranslateAndAddRef) {
    ret(c, cafe_handles::reference(arg(c, 0), arg(c, 1), arg(c, 2), arg(c, 3), false));
}
HLE(coreinit, OSHandle_AddRef) {
    ret(c, cafe_handles::reference(arg(c, 0), arg(c, 1), 0, 0, false));
}
HLE(coreinit, OSHandle_Release) {
    ret(c, cafe_handles::reference(arg(c, 0), arg(c, 1), arg(c, 2), 0, true));
}
