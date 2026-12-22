// Host-only checks. All addresses below refer to the synthetic PPC window.
#include <algorithm>
#include <array>
#include <cassert>
#include <mutex>
#include <random>
#include <thread>

#include "runtime.h"
#include "hle/coreinit_generic_range.inc"

#undef HLE
#define HLE(lib, name) static void name(Cpu* c)
static std::mutex g_mem_mutex;
#include "hle/coreinit_block_heap.inc"

static uint32_t call(PpcFunc f, std::initializer_list<uint32_t> args) {
    Cpu c{};
    std::copy(args.begin(), args.end(), &c.r[3]);
    f(&c);
    return c.r[3];
}

constexpr uint32_t h = 0x10000, t = 0x11000, u = 0x14000, data = 0x20000;
constexpr uint32_t bytes(uint32_t n) { return 16 + n * 20; }
static uint32_t init(uint32_t size, uint32_t trackers, uint32_t flags = 0) {
    return call(MEMInitBlockHeap, {h, data, data + size, trackers ? t : 0, bytes(trackers), flags});
}
static uint32_t left() { return call(MEMGetTrackingLeftInBlockHeap, {h}); }
static uint32_t total() { return call(MEMGetTotalFreeSizeForBlockHeap, {h}); }
static uint32_t alloc(uint32_t size, int32_t align = 0) {
    return call(MEMAllocFromBlockHeapEx, {h, size, uint32_t(align)});
}
static void release(uint32_t p) { call(MEMFreeToBlockHeap, {h, p}); }

static void layout_and_tracking() {
    memset(mem::ptr(h), 0xCC, 0x81);
    assert(init(256, 0) == h);
    assert(ld32(h) == 0x424C4B48 && !memcmp(mem::ptr(h), "BLKH", 4));
    assert(ld32(h + 0x18) == data && ld32(h + 0x1C) == data + 256);
    assert(ld32(h + 0x48) == h + 0x50 && ld32(h + 0x4C) == 1);
    assert(ld32(h + 0x50) == data && ld32(h + 0x54) == data + 255);
    assert(ld32(h + 0x58) == 1 && ld32(h + 0x64) == h + 0x50);
    assert(ld32(h + 0x68) == h + 0x50 && ld8(h + 0x80) == 0xCC);
    assert(!left() && !alloc(4) && total() == 256);
    assert(alloc(256) == data && !total());
    release(data);
    assert(call(MEMAddBlockHeapTracking, {h, t, bytes(1) - 1}) == uint32_t(-4));
    assert(call(MEMAddBlockHeapTracking, {h, t, bytes(1)}) == 0);
    assert(ld32(t + 8) == t + 16 && ld32(t + 12) == 1 && left() == 1);
    assert(!call(MEMAllocFromBlockHeapAt, {h, data + 10, 4}));
    assert(left() == 1 && total() == 256);
    st8(u + bytes(3), 0xAB);
    assert(call(MEMAddBlockHeapTracking, {h, u, bytes(3) + 1}) == 0);
    assert(ld8(u + bytes(3)) == 0xAB && left() == 4);
    assert(call(MEMAddBlockHeapTracking, {h, t, bytes(1)}) == uint32_t(-4));
    assert(call(MEMAddBlockHeapTracking, {h, t - 20, bytes(1)}) == uint32_t(-4));
    assert(call(MEMAllocFromBlockHeapAt, {h, data + 10, 4}) == data + 10);
    assert(left() == 2 && total() == 252);
    assert(!call(MEMAllocFromBlockHeapAt, {h, data + 9, 2}));
    assert(!call(MEMAllocFromBlockHeapAt, {h, data + 255, 2}));
    assert(!call(MEMAllocFromBlockHeapAt, {h, 0, 4}));
    release(data + 11);
    assert(total() == 252);
    release(data + 10);
    release(data + 10);
    assert(total() == 256 && left() == 4);
    assert(ld32(h + 0x64) == ld32(h + 0x68));
    assert(call(MEMDestroyBlockHeap, {h}) == h);
    assert(ld32(h) == 0 && !alloc(1) && !call(MEMDestroyBlockHeap, {h}));
}

static void alignment_and_fill() {
    memset(mem::ptr(data - 1), 0xAA, 131);
    assert(init(129, 10, 1) == h && ld32(h + 0x30) == 1);
    assert(alloc(1) == data && ld8(data) == 0 && ld8(data + 1) == 0xAA);
    assert(alloc(3, 32) == data + 32);
    assert(alloc(7, -16) == data + 112);
    assert(alloc(1, -1) == data + 128);
    assert(call(MEMGetAllocatableSizeForBlockHeapEx, {h, uint32_t(-16)}) == 64);
    assert(alloc(1, 0) == data + 4);
    assert(alloc(1, 1) == data + 1);
    assert(alloc(1, 2) == data + 2);
    assert(left() == 0 && total() == 114);
    release(data + 32);
    release(data + 112);
    release(data);
    release(data + 2);
    release(data + 1);
    release(data + 4);
    release(data + 128);
    assert(total() == 129 && left() == 10);
    assert(alloc(129, -1) == data);
    assert(ld8(data - 1) == 0xAA && ld8(data + 129) == 0xAA);
    assert(init(64, 1, 2) == h && ld8(data) == 0xC3);
    assert(alloc(5) == data && ld8(data + 4) == 0xF3 && ld8(data + 5) == 0xC3);
    release(data);
    assert(ld8(data) == 0xD3 && ld8(data + 5) == 0xC3);
    assert(init(64, 1, 3) == h && alloc(64) == data && ld8(data) == 0);
}

static void invalid_ranges() {
    assert(!call(MEMInitBlockHeap, {0, data, data + 8}));
    assert(!call(MEMInitBlockHeap, {h, data, data}));
    assert(!call(MEMInitBlockHeap, {h, data, data - 1}));
    assert(!call(MEMInitBlockHeap, {h, h, h + 32}));
    assert(!call(MEMInitBlockHeap, {h, 0x03FFFFF0, 0x04000001}));
    assert(!call(MEMInitBlockHeap, {h, data, data + 256, data, bytes(1)}));
    assert(!call(MEMInitBlockHeap, {h, data, data + 256, t, UINT32_MAX}));
    assert(init(256, 4) == h);
    assert(!alloc(0) && !alloc(UINT32_MAX) && !alloc(257, -8));
    assert(!alloc(1, -6) && !alloc(1, INT32_MIN));
    assert(call(MEMAddBlockHeapTracking, {h, 0xFFFFFFF0, 64}) == uint32_t(-4));
    assert(call(MEMAddBlockHeapTracking, {h, h + 4, 64}) == uint32_t(-4));
    assert(left() == 4 && total() == 256);
    st32(t + 16 + 16, t + 16);  // cyclic spare list
    assert(!alloc(1) && total() == 256);
    assert(call(MEMAddBlockHeapTracking, {h, u, bytes(1)}) == uint32_t(-4));
    assert(init(256, 4) == h && alloc(8) == data);
    st32(h + 0x60, 0xFFFFFFFC);  // invalid next descriptor
    release(data);
    assert(!total() && !alloc(1) && ld32(h + 0x58) == 0);
    st32(h + 0x60, h + 0x50);
    assert(!total() && !alloc(1));
}

static void guest_state() {
    assert(init(128, 4) == h);
    assert(alloc(20) == data);
    // Restoring only the PPC image must restore both the active and spare lists.
    std::array<uint8_t, 0x1100> image{};
    memcpy(image.data(), mem::ptr(h), image.size());
    assert(alloc(32, 16) == data + 32 && left() == 1);
    release(data);
    assert(total() == 96);
    memcpy(mem::ptr(h), image.data(), image.size());
    assert(total() == 108 && left() == 3);
    assert(alloc(32, 16) == data + 32 && left() == 1);
    release(data);
    release(data + 32);
    assert(total() == 128 && left() == 4);
}

static void fragmentation() {
    // An independent byte map predicts every first/last-fit decision.
    constexpr uint32_t n = 257;
    assert(init(n, n) == h);
    std::array<bool, n> used{};
    std::vector<std::pair<uint32_t, uint32_t>> live;
    std::mt19937 rng(31);
    for (unsigned step = 0; step < 3000; ++step) {
        if (!live.empty() && rng() % 3 == 0) {
            const size_t i = rng() % live.size();
            auto [offset, size] = live[i];
            release(data + offset);
            std::fill_n(used.begin() + offset, size, false);
            live.erase(live.begin() + i);
        } else {
            const uint32_t size = 1 + rng() % 29, a = 1u << (rng() % 6);
            const bool high = rng() & 1;
            uint32_t expected = 0;
            for (uint32_t i = 0; i + size <= n; i += a) {
                if (std::find(used.begin() + i, used.begin() + i + size, true) != used.begin() + i + size)
                    continue;
                expected = data + i;
                if (!high) break;
            }
            const uint32_t p = alloc(size, high ? -int32_t(a) : int32_t(a));
            assert(p == expected);
            if (p) {
                live.emplace_back(p - data, size);
                std::fill_n(used.begin() + (p - data), size, true);
            }
        }
        assert(total() == uint32_t(std::count(used.begin(), used.end(), false)));
    }
    for (auto [offset, size] : live) release(data + offset);
    assert(total() == n && left() == n);
}

static void concurrent_access() {
    assert(init(256, 32, 4) == h);
    auto worker = [] {
        for (int i = 0; i < 1000; ++i) {
            uint32_t p = alloc(9, 16);
            assert(p && !(p & 15));
            release(p);
        }
    };
    std::thread a(worker), b(worker);
    worker();
    a.join();
    b.join();
    assert(total() == 256 && left() == 32);
}

int main() {
    layout_and_tracking();
    alignment_and_fill();
    invalid_ranges();
    guest_state();
    fragmentation();
    concurrent_access();
}
