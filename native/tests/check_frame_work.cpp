// Production sections are extracted by tests/test_frame_work.py.
#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>
#include "gfx/deko/index_stream.h"
#define NEXO_GENERIC 1
#include "gx2/gx2_cmd.h"

constexpr uint32_t kStreamSliceSize = 1u << 16;
enum { DkIdxFormat_Uint16, DkIdxFormat_Uint32 };
struct StreamAlloc {
    void* cpu{};
    uint64_t gpu{};
    explicit operator bool() const { return cpu; }
};
struct StreamSlice { uint64_t gpu{}; uint32_t size{}; };
struct { struct { uint64_t indexBytes, streamBytes; } perf; } R{};
alignas(16) static std::array<uint8_t, kStreamSliceSize + 48> storage;
static unsigned offset, slow, attempts, uploaded;
static bool full;
namespace rprof {
    static int active = 0;
    enum { kUpIndex };
    struct UploadKind {
        UploadKind(int k) { assert(k == kUpIndex); ++active; }
        ~UploadKind() { --active; }
    };
    bool enabled() { return true; }
    void add_upload(uint32_t size) { assert(active == 1); uploaded += size; }
}
StreamAlloc stream_alloc(uint32_t size, uint32_t align) {
    ++attempts;
    assert(align == 4 && size <= kStreamSliceSize);
    if (full) return {};
    return {storage.data() + offset, 0x1234};
}
StreamSlice stream_upload(const void* ptr, uint32_t size, uint32_t align) {
    ++slow;
    auto a = stream_alloc(size, align);
    if (!a) return {};
    memcpy(a.cpu, ptr, size);
    R.perf.streamBytes += size;
    rprof::add_upload(size);
    return {a.gpu, size};
}
#include "indices.inc"
static_assert(valid_index_range(0, 100, ~0u));
static_assert(valid_index_range(0xfffffff0, 8, 0));
static_assert(valid_index_range(0xfffffff0, 8, 4));
static_assert(!valid_index_range(0xfffffff0, 9, 4));
static_assert(valid_index_range(0xfffffff0, 4, 1));
static_assert(valid_index_range(0xfffffff0, 4, 9));
static_assert(!valid_index_range(0xfffffff0, 5, 1));
static_assert(!valid_index_range(1, ~0u, 9));
static_assert(!valid_index_range(1, 1, 2));
static_assert(converted_index_count(~0u, 0x12) == (1ull << 32));
static_assert(converted_index_count(~0u, 5) == (uint64_t(~0u) - 2) * 3);
static_assert(converted_index_count(0, 0x12) == 0);
static_assert(converted_index_count(3, 0x14) == 0);
static_assert(converted_index_count(7, 0x14) == 12);
static_assert(converted_index_count(7, 0x13) == 6);
static void clear_buffer() {
    R = {};
    slow = attempts = uploaded = 0;
    storage.fill(0x5a);
}
template<int T>
static void verify(uint32_t n, unsigned skew, uint32_t prim, bool reset, uint32_t marker, unsigned pattern) {
    constexpr unsigned width = (T == 0 || T == 4) ? 2 : 4;
    std::vector<uint8_t> in(n * width + skew);
    uint32_t rng = 43;
    for (auto& byte : in) {
        rng = rng * 1664525u + 1013904223u;
        byte = pattern == 0 ? uint8_t(rng >> 24) : pattern == 1 ? 255 : 0;
    }
    const auto* src = T < 0 || !n ? nullptr : in.data() + skew;
    offset = 16 + (skew % 4) * 4;
    clear_buffer();
    const auto expected = reference<T>(src, n, prim, reset, marker);
    const auto before = R.perf;
    const auto bytes = storage;
    const unsigned calls = attempts;
    clear_buffer();
    const auto got = convert_typed<T>(src, n, prim, reset, marker);
    assert(expected.slice.size == got.slice.size && expected.slice.gpu == got.slice.gpu);
    assert(expected.format == got.format && expected.count == got.count);
    assert(storage == bytes && calls == attempts);
    assert(R.perf.indexBytes == before.indexBytes && R.perf.streamBytes == before.streamBytes);
    assert(uploaded == R.perf.streamBytes && !rprof::active);
    const bool direct = T >= 0 && !reset && n && (prim <= 4 || prim == 6);
    assert(slow == (direct ? 0u : calls));
    if (full && direct) { assert(!got.slice.gpu); return; }
    assert(expected.minIndex == got.minIndex && expected.maxIndex == got.maxIndex);
}
template<int T> static void check_type() {
    full = false;
    for (unsigned n = 0; n <= 65; ++n)
        for (auto prim : {1, 2, 3, 4, 6})
            for (unsigned skew = 0; skew < 8; ++skew)
                verify<T>(n, skew, prim, false, 0, (n + skew) % 3);
    for (auto n : {127, 128, 129, 997, 4095, 8192, 16384})
        verify<T>(n, n % 7, 4, false, 0, 0);
    for (auto prim : {3, 5, 6, 0x12, 0x13, 0x14}) {
        for (auto marker : {0xffffu, ~0u, 0u, 123u})
            for (auto n : {1, 2, 3, 4, 15, 129})
                for (unsigned p = 0; p < 3; ++p)
                    verify<T>(n, 3, prim, true, marker, p);
        verify<T>(33, 2, prim, false, 0, 0);
    }
    full = true;
    verify<T>(37, 5, 4, false, 0, 0);
    if constexpr (T >= 0) {
        clear_buffer();
        auto got = convert_typed<T>(nullptr, ~0u, 4, false, 0);
        assert(!attempts && !uploaded && !got.slice.gpu && got.count == ~0u);
    }
    // Null input proves that the rejection happens before the first source
    // read, even when the original list would have fit without conversion.
    constexpr uint32_t width = T == 0 || T == 4 || T < 0 ? 2 : 4;
    for (auto prim : {5u, 0x12u, 0x13u, 0x14u, 6u}) {
        for (auto n : {kStreamSliceSize / width + (prim == 6), ~0u}) {
            clear_buffer();
            const auto got = convert_typed<T>(nullptr, n, prim, true, 0xffffu);
            assert(got.count && !got.slice.gpu && !attempts && !uploaded && !slow);
        }
    }
    if constexpr (T == 0 || T == 4) {
        clear_buffer();
        const auto widened = convert_typed<T>(nullptr, kStreamSliceSize / 4 + 1, 6, true, 123);
        assert(widened.count && !widened.slice.gpu && !attempts && !uploaded);
    }
}
namespace gx2 {
using uint32 = uint32_t;
std::mutex g_q_mutex;
std::vector<uint32> g_q_pending, g_q_work;
std::condition_variable g_q_cv;
bool g_q_waiting = false;
struct { std::atomic<bool> idle{false}; } g_progress;
namespace threads {
thread_local int core = 1;
int current_core() { return core; }
}
namespace host {
unsigned starts = 0;
template<class F> void start_thread(F, unsigned) { ++starts; }
}
namespace exception_report { void boundary(const char*, void(*)()) {} }
static void render_thread_main() {}
#include "commands.inc"

static void verify_queue(bool direct) {
    // Simulate the consumer's two vectors, including a busy consumer.
    uint32 data[] = {7, 42, 33, 99};
    auto push = [&] { enqueue(OP_DRAW, data, 4); };
    auto drain = [] {
        std::lock_guard<std::mutex> lk(g_q_mutex);
        g_q_work.clear();
        g_q_work.swap(g_q_pending);
    };
    push();
    if (direct) {
        assert(g_q_pending.size() == 5 && t_stage.words.empty());
        return;
    }
    assert(g_q_pending.empty());
    publish_staged();
    assert(g_q_pending.size() == 5 && t_stage.words.empty());
    drain();
    for (unsigned j = 0; j < 256; ++j) {
        for (int i = 0; i < 80; ++i) push();
        auto* transferred = t_stage.words.data();
        enqueue(OP_FLUSH, data, 2);
        assert(t_stage.words.empty() && t_stage.last == SIZE_MAX);
        assert(g_q_pending.data() == transferred && g_q_pending.size() == 403);
        for (int i = 0; i < 80; ++i) push();
        enqueue(OP_FENCE, data, 1);
        assert(g_q_pending.size() == 805);
        drain();
        assert(g_q_work[400] == (OP_FLUSH | (2u << 8)));
        assert(g_q_work[803] == (OP_FENCE | (1u << 8)));
        for (int base : {0, 403}) {
            for (int i = base; i < base + 400; i += 5) {
                assert(g_q_work[i] == (OP_DRAW | (4u << 8)));
                assert(!memcmp(&g_q_work[i + 1], data, sizeof(data)));
            }
        }
    }
    for (auto op : {OP_DRAW_DONE, OP_SWAP, OP_FENCE}) {
        for (int i = 0; i < 64; ++i) push();
        enqueue(op, data, 3);
        assert(t_stage.words.empty() && g_q_pending.size() == 324 && g_q_pending.back() == 33);
        drain();
    }
    g_progress.idle = true;
    for (int i = 0; i < 103; ++i) push();
    assert(g_q_pending.size() == 515 && t_stage.words.empty());
    drain();
    g_progress.idle = false;
    for (int i = 0; i < 205; ++i) push();
    assert(g_q_pending.size() == 1025 && t_stage.words.empty());
    drain();

    if (g_coalesce) {
        Staging s;
        s.last = 0;
        s.words = {OP_SET_REGS | (3u << 8), 100u, 42u, 43u};
        std::vector<uint32> tail(s.words.capacity() + 1, 1234);
        assert(stage_regs(s, 102, tail.data(), uint32(tail.size())));
        assert(s.words[0] == (OP_SET_REGS | ((3u + tail.size()) << 8)));
        s.words[0] = OP_SET_REG_PAIRS | (2u << 8);
        s.words.resize(s.words.capacity());
        assert(stage_regs(s, 200, data, 1));
        assert(s.words[0] == (OP_SET_REG_PAIRS | (4u << 8)) && s.words.back() == 7);
    }

    // One staged producer and two direct producers. Each must preserve FIFO.
    std::atomic<unsigned> finished{};
    auto producer = [&](unsigned id) {
        threads::core = int(id);
        for (uint32 k = 0; k < 10000; ++k) {
            uint32 payload[] = {id, k, ~id, ~k};
            enqueue(OP_DRAW, payload, 4);
        }
        publish_staged();
        ++finished;
    };
    std::thread a(producer, 0), b(producer, 1), c(producer, 2);
    unsigned next[3]{};
    for (;;) {
        const auto done = finished.load() == 3;
        drain();
        assert(g_q_work.size() % 5 == 0);
        for (size_t i = 0; i < g_q_work.size(); i += 5) {
            const uint32* p = &g_q_work[i];
            assert(p[0] == (OP_DRAW | (4u << 8)) && p[1] < 3);
            assert(p[2] == next[p[1]]++ && p[3] == ~p[1] && p[4] == ~p[2]);
        }
        if (done) break;
        std::this_thread::yield();
    }
    a.join(); b.join(); c.join();
    for (auto n : next) assert(n == 10000);
    assert(host::starts == 1);
}
} // namespace gx2

int main(int argc, char** argv) {
    assert(argc == 2);
    if (!strcmp(argv[1], "indices")) {
        check_type<0>(); check_type<4>(); check_type<1>(); check_type<9>(); check_type<-1>();
    } else {
        gx2::verify_queue(!strcmp(argv[1], "direct"));
    }
}
