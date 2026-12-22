// SPDX-License-Identifier: MPL-2.0
// Observe GX2 profiling *markers* on the submitting thread. Software intervals
// count wall time and process-wide renderer progress between markers. Commands
// retire in batches and swaps are submissions. Neither measures GPU cycles.
// No fences, synchronous readbacks, changes to rendering or guest buffer I/O.
//
// ABI evidence: devkitPro/wut cafe/gx2.def lists the imports. decaf-emu
// src/libdecaf/src/cafe/libraries/gx2/gx2_query.h and gx2_enum.h describe
// GX2PerfMetricEnable(data, type, id) -> bool. Other object layouts, result
// formats and collection modes are opaque here. Zero in r3 on acquisition
// and queries is the fallback for unavailable profiling, not a measured value.
namespace gx2::profiling {
struct Sample {
    uint64_t ns, commands, swaps;
};

static Sample sample() {
    return {uint64_t(steady_ns()), g_progress.commands.load(std::memory_order_relaxed),
            g_watch_swaps.load(std::memory_order_relaxed)};
}

struct Totals {
    uint64_t count, ns, commands, swaps;

    void record(Sample begin, Sample end) {
        ++count;
        if (end.ns >= begin.ns) ns += end.ns - begin.ns;
        if (end.commands >= begin.commands) commands += end.commands - begin.commands;
        if (end.swaps >= begin.swaps) swaps += end.swaps - begin.swaps;
    }
};

// Scope families are independent. In particular a pass may contain several
// frames. Ignore excess nested tags in matching pairs, preserving outer spans.
struct Observer {
    static constexpr unsigned max_tags = 8;
    Totals frames, passes, tags;
    Sample frame, pass, stack[max_tags];
    bool frame_open, pass_open;
    unsigned depth;
    uint64_t skipped, unpaired;
    uint64_t metric_requests[4]; // unknown, GPU metric, GPU stat, memory stat
    uint64_t tag_requests, method_requests, queries;

    void begin(Sample& start, bool& open) {
        if (open) ++unpaired;
        start = sample();
        open = true;
    }

    void finish(Sample start, bool& open, Totals& totals) {
        if (open) totals.record(start, sample());
        else ++unpaired;
        open = false;
    }

    void push() {
        if (depth < max_tags) stack[depth++] = sample();
        else {
            ++skipped;
            ++unpaired;
        }
    }

    void pop() {
        if (skipped) --skipped;
        else if (depth) tags.record(stack[--depth], sample());
        else ++unpaired;
    }
};

static thread_local Observer observer{};
static std::atomic<bool> announced{false};
static std::atomic<unsigned> summaries{0};
static constexpr unsigned max_summaries = 8;

static Observer& current() {
    if (!announced.load(std::memory_order_relaxed) &&
        !announced.exchange(true, std::memory_order_relaxed))
        LOG("[gx2-perf] Hardware counters and guest results unavailable. Observing software markers only.");
    return observer;
}

static void report(const Observer& o) {
    unsigned used = summaries.load(std::memory_order_relaxed);
    do {
        if (used >= max_summaries) return;
    } while (!summaries.compare_exchange_weak(used, used + 1, std::memory_order_relaxed));
    using U = unsigned long long;
    LOG("[gx2-perf] software frames=%llu frame_us=%llu commands=%llu swaps=%llu "
        "passes=%llu pass_us=%llu tags=%llu tag_us=%llu dropped=%llu "
        "metric_requests=%llu/%llu/%llu/%llu tag_requests=%llu method_requests=%llu queries=%llu",
        U(o.frames.count), U(o.frames.ns / 1000), U(o.frames.commands), U(o.frames.swaps),
        U(o.passes.count), U(o.passes.ns / 1000), U(o.tags.count), U(o.tags.ns / 1000),
        U(o.unpaired), U(o.metric_requests[0]), U(o.metric_requests[1]), U(o.metric_requests[2]),
        U(o.metric_requests[3]), U(o.tag_requests), U(o.method_requests), U(o.queries));
}

static void unavailable(Cpu* c) {
    auto& o = current();
    ++o.queries;
    ret(c, 0);
}
} // namespace gx2::profiling

HLE(gx2, GX2PerfInit) {
    gx2::profiling::current() = {};
    ret(c, 0);
}
HLE(gx2, GX2PerfFree) {
    auto& o = gx2::profiling::current();
    o.unpaired += o.frame_open + o.pass_open + o.depth;
    gx2::profiling::report(o);
    o = {};
}
HLE(gx2, GX2PerfMetricsClear) { gx2::profiling::current() = {}; }
HLE(gx2, GX2PerfMetricEnable) {
    const uint32_t type = arg(c, 1);
    ++gx2::profiling::current().metric_requests[type <= 3 ? type : 0];
    ret(c, 0);
}
HLE(gx2, GX2PerfTagEnable) { ++gx2::profiling::current().tag_requests; }
HLE(gx2, GX2PerfSetCollectionMethod) { ++gx2::profiling::current().method_requests; }
HLE(gx2, GX2GetPerfMetricType) { gx2::profiling::unavailable(c); }
HLE(gx2, GX2PerfGetNumPasses) { gx2::profiling::unavailable(c); }
HLE(gx2, GX2PerfGetResultByFrame) { gx2::profiling::unavailable(c); }
HLE(gx2, GX2PerfPassStart) {
    auto& o = gx2::profiling::current();
    o.begin(o.pass, o.pass_open);
}
HLE(gx2, GX2PerfPassEnd) {
    auto& o = gx2::profiling::current();
    o.finish(o.pass, o.pass_open, o.passes);
}
HLE(gx2, GX2PerfFrameStart) {
    auto& o = gx2::profiling::current();
    o.begin(o.frame, o.frame_open);
}
HLE(gx2, GX2PerfFrameEnd) {
    auto& o = gx2::profiling::current();
    const bool paired = o.frame_open;
    o.finish(o.frame, o.frame_open, o.frames);
    if (paired && (o.frames.count == 1 || o.frames.count % 600 == 0))
        gx2::profiling::report(o);
}
HLE(gx2, GX2PerfTagStart) { gx2::profiling::current().push(); }
HLE(gx2, GX2PerfTagEnd) { gx2::profiling::current().pop(); }
