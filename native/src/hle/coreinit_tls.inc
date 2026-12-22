// The translated RPX is the sole guest module. Each guest run owns one
// allocation, containing two OSTLSSection entries and its aligned image.
// The host-side record prevents guest writes from changing the free target.
#include "../rpx_tls.h"
namespace cafe_tls {
struct Storage {
    uint32_t owner, table, data, free_fn;
};
static thread_local Storage storage{};
static thread_local bool busy;
struct Guard {
    Guard() { busy = true; }
    ~Guard() { busy = false; }
};

static uint32_t allocate(Cpu* c, uint32_t fn, uint32_t size, uint32_t align) {
    if (!fn) return mem_default_alloc(size, int32_t(align));
    const auto sp = c->r[1];
    if ((sp & 3) || sp < 0x50 || !cafe_sync::mapped(sp - 0x50, 0x50)) return 0;
    // Keep the output parameter separate from guest_call's linkage area.
    const auto out = sp - 16;
    c->r[1] = out;
    st32(out, 0);
    uint32_t status;
    try {
        status = guest_call(c, fn, {size, align, out});
    } catch (const GuestExit&) {
        c->r[1] = sp;
        throw;
    }
    c->r[1] = sp;
    return status ? 0 : ld32(out);
}

static uint32_t address(Cpu* c, uint32_t index) {
    if (busy || (index & 3) || !cafe_sync::mapped(index, 8) ||
        ld32(index) != main_module) return 0;
    const auto offset = ld32(index + 4), thread = threads::current_thread();
    if (offset >= image.bytes.size() || !cafe_sync::mapped(thread, 0x6a0)) return 0;
    if (storage.owner) return storage.owner == thread ? storage.data + offset : 0;
    Guard guard;
    uint32_t alloc, free;
    {
        std::lock_guard<std::mutex> hold(g_dyn_mutex);
        alloc = cafe_loader::tls_alloc;
        free = cafe_loader::tls_free;
    }
    const auto align = image.alignment; // at least 16, enough for both sections
    const auto size = align + uint32_t(image.bytes.size());
    const auto table = allocate(c, alloc, size, align);
    if ((table & (align - 1)) || !cafe_sync::mapped(table, size) ||
        (table < thread + 0x6a0 && table + size > thread) ||
        (table < index + 8 && table + size > index)) return 0;
    const auto data = table + align;
    std::memset(mem::ptr(table), 0, align);
    std::memcpy(mem::ptr(data), image.bytes.data(), image.bytes.size());
    st32(table + 8, data);
    st16(thread + 0x664, 2);
    st32(thread + 0x668, table);
    storage = {thread, table, data, free};
    return data + offset;
}

// Called before the thread exits, while its stack and guest core are valid.
// A host worker can then run another job at the very same OSThread address.
void release(Cpu* c) {
    if (!storage.owner || busy) return;
    Guard guard;
    const auto old = storage;
    storage = {};
    st16(old.owner + 0x664, 0);
    st32(old.owner + 0x668, 0);
    if (!old.free_fn) return mem_default_free(old.table);
    const auto sp = c->r[1];
    try {
        guest_call(c, old.free_fn, {old.table});
    } catch (const GuestExit&) {
        c->r[1] = sp;
    }
}
}
HLE(coreinit, __tls_get_addr) { ret(c, cafe_tls::address(c, arg(c, 0))); }
