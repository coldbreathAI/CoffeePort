// An IPC pool belongs to the guest. The aligned header and circular FIFO
// precede the messages in the caller's buffer. Validate every stored index
// before using it, including when a guest reuses or overwrites the buffer.
namespace cafe_ipc {
constexpr uint32_t magic = 0x0badf00d, header = 0x6c;
static std::mutex gate;
struct Pool {
    uint32_t h, stride = 0, count = 0, begin = 0, available = 0, read = 0, write = 0;
    uint32_t slot(uint32_t i) const { return h + header + 4 * i; }
    bool message(uint32_t p) const {
        return p >= begin && (p - begin) % stride == 0 && (p - begin) / stride < count;
    }
    bool open() {
        if (!cafe_sync::mapped(h, header) || ld32(h) != magic) return false;
        const auto base = ld32(h + 4), total = ld32(h + 8);
        stride = ld32(h + 0x14);
        count = ld32(h + 0x1c);
        begin = ld32(h + 0x20);
        write = ld32(h + 0x28);
        read = ld32(h + 0x2c);
        available = ld32(h + 0x30);
        return cafe_sync::mapped(base, total) && h == ((base + 63) & ~63u) &&
               count && stride && !(stride & 63) && !(begin & 63) &&
               begin >= h + header + uint64_t(count) * 4 && begin < base + total &&
               count <= (base + total - begin) / stride &&
               write < count && available <= count &&
               (available ? read < count && (read + available) % count == write : read == UINT32_MAX);
    }
};
}
HLE(coreinit, IPCBufPoolCreate) {
    using namespace cafe_ipc;
    const auto base = arg(c, 0), bytes = arg(c, 1), size = arg(c, 2), out = arg(c, 3);
    const auto h = (base + 63) & ~63u, step = (size + 63) & ~63u;
    if (!step || !cafe_sync::mapped(base, bytes) || (out && !cafe_sync::mapped(out, 4)) ||
        h + header >= base + bytes || step > bytes) { ret(c, 0); return; }
    const auto end = base + bytes;
    auto count = (end - h - header) / (step + 4);
    auto begin = (h + header + count * 4 + 63) & ~63u;
    if (count && begin + uint64_t(count) * step > end) {
        --count;
        begin = (h + header + count * 4 + 63) & ~63u;
    }
    if (!count || (out && uint64_t(out) + 4 > h && out < end)) { ret(c, 0); return; }
    std::lock_guard<std::mutex> hold(gate);
    memset(mem::ptr(h), 0, end - h);
    st32(h, magic);
    st32(h + 4, base);
    st32(h + 8, bytes);
    st32(h + 0x0c, arg(c, 4));
    st32(h + 0x14, step);
    st32(h + 0x18, step);
    st32(h + 0x1c, count);
    st32(h + 0x20, begin);
    st32(h + 0x24, count * 4);
    st32(h + 0x30, count);
    st32(h + 0x34, count);
    st32(h + 0x38, h + header);
    st32(h + 0x3c, 0x6d557458);
    st32(h + 0x50, h + 0x3c);
    for (uint32_t i = 0; i < count; ++i) st32(h + header + 4 * i, begin + i * step);
    if (out) st32(out, count);
    ret(c, h);
}
HLE(coreinit, IPCBufPoolAllocate) {
    std::lock_guard<std::mutex> hold(cafe_ipc::gate);
    cafe_ipc::Pool pool{arg(c, 0)};
    if (!pool.open() || !pool.available || arg(c, 1) > pool.stride) { ret(c, 0); return; }
    const auto p = ld32(pool.slot(pool.read));
    if (!pool.message(p)) { ret(c, 0); return; }
    st32(pool.slot(pool.read), 0);
    st32(pool.h + 0x30, --pool.available);
    st32(pool.h + 0x2c, pool.available ? (pool.read + 1) % pool.count : UINT32_MAX);
    ret(c, p);
}
HLE(coreinit, IPCBufPoolFree) {
    std::lock_guard<std::mutex> hold(cafe_ipc::gate);
    cafe_ipc::Pool pool{arg(c, 0)};
    const auto p = arg(c, 1);
    if (!pool.open() || !pool.message(p)) { ret(c, uint32_t(-4)); return; }
    if (pool.available == pool.count) { ret(c, uint32_t(-8)); return; }
    for (uint32_t i = 0; i < pool.available; ++i)
        if (ld32(pool.slot((pool.read + i) % pool.count)) == p) { ret(c, uint32_t(-4)); return; }
    st32(pool.slot(pool.write), p);
    if (!pool.available) st32(pool.h + 0x2c, pool.write);
    st32(pool.h + 0x28, (pool.write + 1) % pool.count);
    st32(pool.h + 0x30, pool.available + 1);
    ret(c, 0);
}
HLE(coreinit, IPCBufPoolGetAttributes) {
    std::lock_guard<std::mutex> hold(cafe_ipc::gate);
    cafe_ipc::Pool pool{arg(c, 0)};
    const auto out = arg(c, 1);
    if (!pool.open() || !cafe_sync::mapped(out, 12)) { ret(c, uint32_t(-4)); return; }
    st32(out, pool.stride);
    st32(out + 4, pool.count);
    st32(out + 8, pool.available);
    ret(c, 0);
}
