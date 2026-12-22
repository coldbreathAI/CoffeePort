// SPDX-License-Identifier: MPL-2.0
// Guest-owned SmdSimpleBufPool, using the public coreinit/smd.h layout.
// The allocation bitmap follows the header in guest memory. Validate all
// mutable header words before using them to derive an address.
namespace cafe_smd {
static std::mutex gate;
constexpr uint32_t bad = UINT32_MAX;
struct Layout {
    uint32_t stride, first, end;
};
static bool layout(uint32_t p, uint32_t bytes, uint32_t size, uint32_t n,
                   uint32_t mode, Layout& result) {
    if ((p & 3) || mode > 2 || !size || !n || bytes < 0x80 ||
        !writable_buffer(p, bytes) || size > bytes || n > bytes / size) return false;
    const uint64_t stride = (uint64_t(size) + 31) & ~uint64_t(31);
    const uint64_t start = (uint64_t(p) + 0x80 + (uint64_t(n)+7)/8 + 31) & ~uint64_t(31);
    const uint64_t end = start + stride * n;
    if (end > uint64_t(p) + bytes || end > UINT32_MAX) return false;
    result = {uint32_t(stride), uint32_t(start), uint32_t(end)};
    return true;
}
static bool outside(uint32_t dst, uint32_t bytes, uint32_t p, uint32_t end) {
    return !(dst & 3) && writable_buffer(dst, bytes) &&
           (uint64_t(dst) + bytes <= p || dst >= end);
}
enum class Pool { Create, Alloc, Free, Stats };
static uint32_t pool(Cpu* c, Pool op) {
    std::lock_guard<std::mutex> hold(gate);
    const auto p = arg(c,0), a = arg(c,1), b = arg(c,2);
    Layout L{};
    if (op == Pool::Create) {
        const auto count = arg(c,3), mode = arg(c,4);
        if (!layout(p,a,b,count,mode,L)) return 0;
        std::memset(mem::ptr(p), 0, L.first - p);
        st32(p,p); st32(p+0x30,p); st32(p+0x34,a); st32(p+0x38,mode);
        st32(p+0x3c,b); st32(p+0x40,L.stride); st32(p+0x44,count);
        st32(p+0x48,L.first); st32(p+0x4c,L.end);
        return p;
    }
    if ((p & 3) || !writable_buffer(p,0x80) || ld32(p)!=p || ld32(p+0x30)!=p) return bad;
    const auto n = ld32(p+0x44), used = ld32(p+0x50);
    if (!layout(p,ld32(p+0x34),ld32(p+0x3c),n,ld32(p+0x38),L) ||
        L.stride!=ld32(p+0x40) || L.first!=ld32(p+0x48) ||
        L.end!=ld32(p+0x4c) || used > n) return bad;
    if (op == Pool::Stats) {
        if (a == b || !outside(a,4,p,L.end) || !outside(b,4,p,L.end)) return bad;
        st32(a,used); st32(b,ld32(p+0x54));
        return 0;
    }
    if (op == Pool::Alloc) {
        if (used == n || !outside(a,4,p,L.end)) return bad;
        for (uint32_t i = 0; i < n; ++i) {
            const auto addr = p + 0x80 + i/8;
            const auto mask = 1u << (i%8);
            if (ld8(addr) & mask) continue;
            st8(addr,ld8(addr) | mask);
            st32(p+0x50,used+1);
            st32(a,L.first+i*L.stride);
            return 0;
        }
        return bad;
    }
    if (used && a >= L.first && a < L.end && (a-L.first)%L.stride == 0) {
        const auto i = (a-L.first)/L.stride;
        const auto addr = p + 0x80 + i/8;
        const auto mask = 1u << (i%8);
        if (ld8(addr) & mask) {
            st8(addr,ld8(addr) & ~mask);
            st32(p+0x50,used-1);
            return 0;
        }
    }
    const auto errors = ld32(p+0x54);
    if (errors != UINT32_MAX) st32(p+0x54,errors+1);
    return bad;
}
}
HLE(coreinit, smdSimpleBufPoolCreate) { ret(c, cafe_smd::pool(c, cafe_smd::Pool::Create)); }
HLE(coreinit, smdSimpleBufAlloc) { ret(c, cafe_smd::pool(c, cafe_smd::Pool::Alloc)); }
HLE(coreinit, smdSimpleBufFree) { ret(c, cafe_smd::pool(c, cafe_smd::Pool::Free)); }
HLE(coreinit, smdSimpleBufGetStatistics) { ret(c, cafe_smd::pool(c, cafe_smd::Pool::Stats)); }
