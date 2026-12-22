// SPDX-License-Identifier: MPL-2.0
// Exercise the real HLE register ABI. No guest memory or GPU is mapped.
#include <cassert>
#include <cstdarg>
#include <cstring>
#include <mutex>
#include <thread>
#include "../src/runtime.h"

#undef HLE_CALL_MARK
#undef HLE_BODY_CALL
#define HLE_CALL_MARK(c, name)
#define HLE_BODY_CALL(lib, name, c) hle_impl_##lib##_##name(c)
HleReg::HleReg(const char* l, const char* n, PpcFunc f) : lib(l), name(n), fn(f) {}

static std::mutex log_lock;
static std::vector<std::string> lines;
void log_msg(const char* fmt, ...) {
    char text[512];
    va_list ap;
    va_start(ap, fmt);
    int size = std::vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    assert(size > 0 && size < int(sizeof(text)));
    std::lock_guard lock(log_lock);
    lines.emplace_back(text);
}

namespace gx2 {
static std::atomic<int64_t> tick{0};
static int64_t steady_ns() { return tick.load(); }
static struct { std::atomic<uint64_t> commands{0}; } g_progress;
}
static std::atomic<uint64_t> g_watch_swaps{0};
#include "../src/gx2/generic_profiling.inc"

static void call(PpcFunc fn, bool unavailable = false, uint32_t type = 0xffffffff) {
    Cpu cpu{}, expected{};
    for (auto& r : cpu.r) r = 0xfffffffcu;
    cpu.r[4] = type;
    cpu.f[1].ps0 = 123.5;
    std::memcpy(&expected, &cpu, sizeof(cpu));
    if (unavailable) expected.r[3] = 0;
    fn(&cpu);
    assert(!std::memcmp(&cpu, &expected, sizeof(cpu)));
}

static void test_metrics() {
    const auto& o = gx2::profiling::observer;
    call(imp_gx2_GX2PerfInit, true);
    for (auto type : {0u, 1u, 2u, 3u, 4u, UINT32_MAX})
        call(imp_gx2_GX2PerfMetricEnable, true, type);
    assert(o.metric_requests[0] == 3);
    for (unsigned i = 1; i < 4; ++i) assert(o.metric_requests[i] == 1);
    call(imp_gx2_GX2PerfTagEnable);
    call(imp_gx2_GX2PerfSetCollectionMethod);
    assert(o.tag_requests == 1 && o.method_requests == 1);
    call(imp_gx2_GX2GetPerfMetricType, true);
    call(imp_gx2_GX2PerfGetNumPasses, true);
    call(imp_gx2_GX2PerfGetResultByFrame, true);
    assert(o.queries == 3 && lines.size() == 1);
    assert(lines.front().find("unavailable") != std::string::npos);
    call(imp_gx2_GX2PerfMetricsClear);
    assert(!o.queries && !o.metric_requests[2] && !o.tag_requests && !o.method_requests);
}

static void test_intervals() {
    const auto& o = gx2::profiling::observer;
    gx2::tick = 5000;
    gx2::g_progress.commands = 100;
    g_watch_swaps = 5;
    call(imp_gx2_GX2PerfPassStart);
    gx2::tick = 8000;
    call(imp_gx2_GX2PerfFrameStart);
    call(imp_gx2_GX2PerfTagStart);
    gx2::tick = 9000;
    call(imp_gx2_GX2PerfTagStart);
    gx2::tick = 10500;
    call(imp_gx2_GX2PerfTagEnd);
    gx2::g_progress.commands = 111;
    gx2::tick = 11000;
    call(imp_gx2_GX2PerfTagEnd);
    gx2::tick = 17000;
    g_watch_swaps = 6;
    call(imp_gx2_GX2PerfFrameEnd);
    assert(o.frames.count == 1 && o.frames.ns == 9000 && o.frames.commands == 11 && o.frames.swaps == 1);
    assert(o.tags.count == 2 && o.tags.ns == 4500 && o.tags.commands == 11 && !o.tags.swaps);
    assert(lines.size() == 2 && lines.back().find("frame_us=9 commands=11 swaps=1") != std::string::npos);
    call(imp_gx2_GX2PerfFrameStart);
    gx2::tick = 21000;
    call(imp_gx2_GX2PerfFrameEnd);
    gx2::tick = 23000;
    call(imp_gx2_GX2PerfPassEnd);
    assert(o.frames.count == 2 && o.frames.ns == 13000);
    assert(o.passes.count == 1 && o.passes.ns == 18000 && !o.unpaired);
    call(imp_gx2_GX2PerfGetResultByFrame, true);
    call(imp_gx2_GX2PerfFree);
    assert(!o.frames.count && !o.passes.count && !o.tags.count);
    assert(lines.back().find("passes=1 pass_us=18") != std::string::npos);
}

static void test_bad_order() {
    const auto& o = gx2::profiling::observer;
    call(imp_gx2_GX2PerfPassEnd);
    call(imp_gx2_GX2PerfFrameEnd);
    call(imp_gx2_GX2PerfTagEnd);
    call(imp_gx2_GX2PerfFrameStart);
    call(imp_gx2_GX2PerfFrameStart);
    assert(o.unpaired == 4 && !o.frames.count && !o.passes.count && !o.tags.count);
    gx2::g_progress.commands = 0;
    gx2::tick = 0;
    g_watch_swaps = 0;
    call(imp_gx2_GX2PerfFrameEnd);
    assert(o.frames.count == 1 && !o.frames.ns && !o.frames.commands && !o.frames.swaps);
    for (unsigned i = 0; i < o.max_tags + 4096; ++i) call(imp_gx2_GX2PerfTagStart);
    assert(o.depth == o.max_tags && o.skipped == 4096);
    for (unsigned i = 0; i < 4096; ++i) call(imp_gx2_GX2PerfTagEnd);
    assert(o.depth == o.max_tags && !o.tags.count && !o.skipped);
    for (unsigned i = 0; i < o.max_tags; ++i) call(imp_gx2_GX2PerfTagEnd);
    assert(!o.depth && o.tags.count == o.max_tags);
    call(imp_gx2_GX2PerfTagStart);
    call(imp_gx2_GX2PerfPassStart);
    call(imp_gx2_GX2PerfMetricsClear);
    assert(!o.depth && !o.pass_open && !o.unpaired);
}

static void test_isolation_and_log_limit() {
    const auto& o = gx2::profiling::observer;
    call(imp_gx2_GX2PerfFrameStart);
    std::thread workers[4];
    for (auto& worker : workers) worker = std::thread([] {
        const auto& local = gx2::profiling::observer;
        assert(!local.frame_open);
        for (int i = 0; i < 100; ++i) {
            call(imp_gx2_GX2PerfInit, true);
            call(imp_gx2_GX2PerfFrameStart);
            call(imp_gx2_GX2PerfFrameEnd);
            assert(local.frames.count == 1 && !local.unpaired);
            call(imp_gx2_GX2PerfFree);
        }
    });
    for (auto& worker : workers) worker.join();
    assert(o.frame_open && !o.frames.count);
    call(imp_gx2_GX2PerfFrameEnd);
    assert(o.frames.count == 1 && !o.unpaired);
    assert(lines.size() == 1 + gx2::profiling::max_summaries);
    for (const auto& line : lines) assert(line.find("fffffffc") == std::string::npos);
}

int main() {
    test_metrics();
    test_intervals();
    test_bad_order();
    test_isolation_and_log_limit();
}
