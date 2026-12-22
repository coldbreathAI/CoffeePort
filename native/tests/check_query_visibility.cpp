// Timestamp visibility, out-of-order polling and report reuse. Only the GPU
// memory and fences are simulated. The ring, callbacks and guest reads are real.
#define NEXO_GENERIC 1
#include "gx2/generic_display.h"
#include "gx2/generic_gpu.h"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <mutex>
#include <unordered_map>

namespace mem {
alignas(16) uint8_t bytes[1024]{};
uint8_t* ptr(uint32_t addr) { assert(addr < sizeof bytes); return bytes + addr; }
}
namespace gfxdk {
struct { uint64_t frame = 0; int queue = 0, cmd = 0; } R;
struct GpuPasses { static constexpr uint32_t kSlots = 2; };
constexpr uint32_t kQuerySize = 16 * (GpuPasses::kSlots + 6);
alignas(16) uint8_t data[kQuerySize]{};
struct Block { uint8_t* cpu; uint64_t gpu; };
Block query_memory() { return {data, 0}; }
uint64_t counterWrites = 0;
void begin_commands() {}
void submit_commands(const char*) {}
bool frame_done(uint64_t) { return false; }
}
enum DkCounter { DkCounter_SamplesPassed, DkCounter_PrimitivesGenerated,
                 DkCounter_TransformFeedbackPrimitivesWritten };
using DkGpuAddr = uint64_t;
uint64_t value = 0, issued = 0, complete = 0, waits = 0, logged = 0;
uint64_t probes = 0;
constexpr int DkResult_Success = 0;
struct DkFence { uint64_t id; };
void dkCmdBufReportCounter(int, DkCounter, DkGpuAddr gpu) {
    assert(gpu >= 16*gfxdk::GpuPasses::kSlots && gpu < gfxdk::kQuerySize && !(gpu % 16));
    memcpy(gfxdk::data + gpu, &value, sizeof value);
}
void dkQueueSignalFence(int, DkFence* fence, bool) { fence->id = ++issued; }
int dkFenceWait(DkFence* fence, int64_t ns) {
    assert(ns == 0);
    ++probes;
    return fence->id <= complete ? DkResult_Success : 1;
}
void dkQueueFlush(int) {}
void dkQueueWaitIdle(int) { ++waits; complete = issued; }
void fatal(const char*) { std::abort(); }
#define LOG(...) (++::logged)
#include "timestamp.inc"
#include "gfx/deko/generic_queries.inc"

int main() {
    using namespace gx2;
    constexpr uint32_t a=64, b=128, c=192, d=256;
    auto measure = [](uint32_t dst, uint64_t count) {
        extra::query_mark(dst, 0, false);
        value+=count;
        extra::query_mark(dst, 0, true);
    };
    auto ready = [](uint32_t dst, uint64_t expected) {
        uint64_t delta = 0;
        assert(extra::samples(mem::ptr(dst), delta) && delta == expected);
    };
    auto empty = [](uint32_t dst) {
        const uint8_t zero[64]{};
        assert(!memcmp(mem::ptr(dst), zero, 64));
    };

    // The guest polls the raw query bytes after waiting on a GPU timestamp.
    // Its next swap has not run yet. Both visible and zero results are valid.
    measure(a, 99);
    measure(b, 0);
    display::signal(1);
    measure(c, 31);
    display::signal(2);
    assert(display::retired() == 0);
    empty(a); empty(b); empty(c);
    complete = 1;
    assert(display::retired() == 1);
    ready(a, 99); ready(b, 0); empty(c);
    extra::query_collect(false);
    assert(logged == 2 && !waits);
    assert(extra::stats.visible == 1 && extra::stats.zero == 1 && extra::stats.by_stamp == 2);
    complete = 2;
    assert(display::retired() == 2);
    ready(c, 31);
    assert(!waits);

    // Cancel an older generation before its GPU fence signals.
    measure(a, 5);
    display::signal(3);
    measure(a, 42);
    complete = 3;
    assert(display::retired() == 3);
    empty(a);
    extra::query_collect(true);
    ready(a, 42);
    assert(waits == 1);
    // Begin and end can be submitted separately. A begin report alone
    // must not be interpreted as a complete zero-coverage result.
    extra::query_mark(b, 0, false);
    display::signal(4);
    value += 13;
    extra::query_mark(b, 0, true);
    complete = 4;
    assert(display::retired() == 4);
    uint64_t delta;
    assert(!extra::samples(mem::ptr(b), delta));
    extra::query_collect(true);
    ready(b, 13);
    assert(waits == 2);
    // An explicit drain can overtake a marker. Ring slots can roll over
    // before that marker is polled. It must not publish the new data.
    measure(a, 11);
    display::signal(5);
    measure(b, 12);
    measure(c, 13);
    measure(d, 14);  // the test ring only holds six reports
    assert(waits == 3 && display::retired() == 5);
    ready(a, 11); ready(b, 12); ready(c, 13); empty(d);
    display::signal(6);
    complete = 6;
    assert(display::retired() == 6);
    ready(d, 14);
    extra::query_collect(true);
    assert(waits == 3);
    // Stream-out reports share the ring, but are not visibility queries.
    const uint64_t visible = extra::stats.visible, zero = extra::stats.zero;
    extra::query_mark(a, 1, false);
    value += 1;
    extra::software_primitives_written += 2;
    extra::query_mark(a, 1, true);
    extra::software_primitives_written += 17; // after end, before retirement
    display::signal(7);
    complete = 7;
    gfxdk::R.frame = 150;
    extra::query_collect(false);
    assert(display::retired() == 7 && logged == 4);
    assert(extra::stats.visible == visible && extra::stats.zero == zero);
    uint64_t generated, written;
    assert(extra::primitives(mem::ptr(a), generated, written) && generated == 1 && written == 3);

    // The guest waits for the previous timestamp. Then it checks raw bytes
    // of the current query, skipping the API entirely when all 64 are zero.
    // No draw, swap or explicit read occurs in between these two moments.
    display::signal(8);
    const auto idle = probes;
    extra::query_poll_ready();
    assert(probes == idle);
    measure(b, 23);
    measure(c, 0);
    display::signal(9);
    complete = 8;
    assert(display::retired() == 8);
    extra::query_poll_ready();
    empty(b); empty(c);
    complete = 9;
    empty(b); empty(c);
    extra::query_poll_ready();
    ready(b, 23); ready(c, 0);
    assert(extra::stats.host == 2 && waits == 3);
    const auto done = probes;
    extra::query_poll_ready();
    assert(probes == done && !extra::watching.load());
    // Count only API reads in the guest counters, including genuine zeros.
    assert(extra::read_samples(mem::ptr(b), delta, false) && delta == 23);
    assert(extra::read_samples(mem::ptr(c), delta, false) && delta == 0);
    assert(extra::query_reads.visible == 1 && extra::query_reads.zero == 1);

    // A CPU reset overtakes an old submitted query. Its fence can still
    // retire but must not publish the stale value into the new generation.
    measure(d, 99);
    display::signal(10);
    auto cancelled = extra::stats.cancelled;
    extra::query_prepare(d);
    complete = 10;
    extra::query_poll_ready();
    empty(d);
    assert(extra::stats.cancelled == cancelled + 2);
    assert(!extra::read_samples(mem::ptr(d), delta, false));
    // A second reset overtakes both queued commands of the first generation.
    extra::query_prepare(d);
    extra::query_mark(d, 0, false, true);
    value += 31;
    extra::query_mark(d, 0, true);
    display::signal(11);
    complete = 11;
    extra::query_poll_ready();
    empty(d);
    assert(extra::stats.cancelled == cancelled + 4);
    extra::query_mark(d, 0, false, true);
    value += 45;
    extra::query_mark(d, 0, true);
    display::signal(12);
    complete = 12;
    extra::query_poll_ready();
    assert(extra::read_samples(mem::ptr(d), delta, true) && delta == 45);
    assert(extra::query_reads.visible == 2 && extra::query_reads.zero == 1);
    assert(extra::query_reads.deferred == 1 && extra::query_reads.unresolved == 0);
    assert(extra::queued_begins.empty() && extra::stats.host == 3 && waits == 3);
    assert(display::retired() == 12);
}
