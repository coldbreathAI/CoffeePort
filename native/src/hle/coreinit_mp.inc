// SPDX-License-Identifier: MPL-2.0
// Cafe MP tasks. Layouts follow devkitPro/wut coreinit/taskqueue.h.
// The guest owns the queue, entries and counters. Dequeue advances a cursor,
// so reset can replay the original task list without any host-side registry.
namespace cafe_mp {
using U = uint32_t;
enum : U {
    initial = 1, ready = 2,
    running = 4, completed = 8,                       // task
    stopping = 4, stopped = 8, finished = 16,         // queue
    qState = 4, total = 8, pending = 12, active = 16, done = 24,
    next = 0x24, size = 0x30, buffer = 0x38, capacity = 0x3c, qBytes = 0x50,
    owner = 4, state = 8, func = 12, first = 16, second = 20,
    result = 24, core = 28, duration = 32, user = 40, tBytes = 0x2c
};
// Protect short guest metadata transactions. Neither callbacks nor blocking
// scheduler operations may run under this lock.
static std::mutex gate;
static bool span(U p, U bytes) {
    return !(p & 3) && cafe_sync::mapped(p, bytes) &&
           (p < mem::kRuntimeEnd || p >= mem::kFgBucket);
}
static bool array(U p, U count) {
    return !count || (count <= UINT32_MAX / 4 && span(p, 4 * count));
}
static bool separate(U a, U as, U b, U bs) {
    return !as || !bs || uint64_t(a) + as <= b || uint64_t(b) + bs <= a;
}
static bool valid_task(U t) {
    if (!span(t, tBytes) || ld32(t) != t) return false;
    const auto s = ld32(t + state);
    return s == initial || s == ready || s == running || s == completed;
}
static bool valid_queue(U q) {
    if (!span(q, qBytes) || ld32(q) != q) return false;
    const auto s = ld32(q + qState), n = ld32(q + size);
    const auto p = ld32(q + buffer), cap = ld32(q + capacity);
    return s && s <= finished && !(s & (s - 1)) &&
           ld32(q + next) <= n && n <= cap && n == ld32(q + total) &&
           uint64_t(ld32(q + pending)) + ld32(q + active) + ld32(q + done) == n &&
           array(p, cap) && separate(q, qBytes, p, 4 * cap);
}
static bool belongs(U t, U q) {
    return valid_task(t) && ld32(t + owner) == q &&
        separate(t, tBytes, q, qBytes) &&
        separate(t, tBytes, ld32(q + buffer), 4 * ld32(q + capacity));
}
static void reset_task(U t, U s) {
    st32(t + state, s);
    st32(t + result, 0);
    st32(t + core, 3);
    st64(t + duration, 0);
}
static bool reset(U q) {
    if (!valid_queue(q) || ld32(q + active)) return false;
    const auto s = ld32(q + qState), n = ld32(q + size), p = ld32(q + buffer);
    if (s != stopped && s != finished) return false;
    for (U i = 0; i < n; ++i)
        if (!belongs(ld32(p + i*4), q)) return false;
    for (U i = 0; i < n; ++i) reset_task(ld32(p + i*4), ready);
    st32(q + qState, initial);
    st32(q + pending, n);
    st32(q + done, 0);
    st32(q + next, 0);
    return true;
}
static bool enqueue(U q, U t) {
    if (!valid_queue(q) || !valid_task(t) || ld32(t + state) != initial) return false;
    const auto n = ld32(q + size), p = ld32(q + buffer), cap = ld32(q + capacity);
    if (n >= cap || !separate(q, qBytes, t, tBytes) || !separate(p, cap*4, t, tBytes))
        return false;
    st32(p + 4*n, t);
    st32(t + owner, q);
    st32(t + state, ready);
    st32(q + total, n + 1);
    st32(q + size, n + 1);
    st32(q + pending, ld32(q + pending) + 1);
    if (ld32(q + qState) == finished) st32(q + qState, ready);
    return true;
}
static U dequeue(U q, U out, U limit, bool single) {
    if (!valid_queue(q) || ld32(q + qState) != ready) return 0;
    const auto start = ld32(q + next), p = ld32(q + buffer);
    const auto count = std::min(ld32(q + size) - start, limit);
    if (!count || (!single && (!array(out, count) ||
        !separate(out, count*4, q, qBytes) ||
        !separate(out, count*4, p, ld32(q + capacity)*4)))) return 0;
    for (U i = 0; i < count; ++i) {
        const auto t = ld32(p + (start+i)*4);
        if (!belongs(t, q) || (!single && !separate(out, count*4, t, tBytes))) return 0;
    }
    st32(q + next, start + count);
    if (single) return ld32(p + start*4);
    std::memcpy(mem::ptr(out), mem::ptr(p + start*4), 4*count);
    return count;
}

struct Job {
    U task, fn, a, b;
};
static bool claim(U q, U t, Job& job) {
    if (!belongs(t, q) || ld32(t + state) != ready || !ld32(q + pending)) return false;
    const U f = ld32(t + func);
    if (!f || (f & 3) || !dispatch::lookup(f)) return false;
    const auto id = threads::current_core();
    job = {t, f, ld32(t + first), ld32(t + second)};
    st32(t + state, running);
    st32(t + core, id < 0 ? 1u : U(id));
    st32(q + pending, ld32(q + pending) - 1);
    st32(q + active, ld32(q + active) + 1);
    return true;
}
// If guest code unwinds (e.g. OSExitThread), release this worker's
// outstanding claims. Stop once other workers drain, allowing MPResetTaskQ
// to replay the original list. Never rewind across another worker's cursor.
struct Claims {
    U q;
    const Job* jobs;
    size_t count;
    size_t consumed = 0;
    ~Claims() {
        if (consumed == count) return;
        std::lock_guard hold(gate);
        if (!valid_queue(q)) return;
        bool released = false;
        for (size_t i = consumed; i < count && ld32(q + active); ++i) {
            const auto t = jobs[i].task;
            if (!belongs(t, q) || ld32(t + state) != running ||
                ld32(t + func) != jobs[i].fn) continue;
            reset_task(t, ready);
            st32(q + active, ld32(q + active) - 1);
            st32(q + pending, ld32(q + pending) + 1);
            released = true;
        }
        if (released) st32(q + qState, ld32(q + active) ? stopping : stopped);
    }
};
static bool execute(Cpu* c, U q, const Job& job) {
    {
        std::lock_guard hold(gate);
        if (!valid_queue(q) || !belongs(job.task, q) || ld32(job.task + state) != running ||
            ld32(job.task + func) != job.fn || !ld32(q + active)) return false;
    }
    const auto start = timebase::guest_now();
    const auto value = guest_call(c, job.fn, {job.a, job.b});
    const auto elapsed = timebase::guest_now() - start;
    std::lock_guard hold(gate);
    const U t = job.task;
    // A guest callback can inspect the queue, request a stop, append work
    // or replace its storage. Never publish into a replaced task.
    if (!valid_queue(q) || !belongs(t, q) || ld32(t + state) != running ||
        ld32(t + func) != job.fn || !ld32(q + active)) return false;
    st32(t + result, value);
    st64(t + duration, elapsed);
    st32(t + state, completed);
    const U left = ld32(q + active) - 1;
    st32(q + active, left);
    st32(q + done, ld32(q + done) + 1);
    if (ld32(q + done) == ld32(q + total)) st32(q + qState, finished);
    else if (!left && ld32(q + qState) == stopping) st32(q + qState, stopped);
    return true;
}
static bool run_one(Cpu* c, U t) {
    Job job;
    U q;
    {
        std::lock_guard hold(gate);
        if (!valid_task(t) || !span(c->r[1] - 0x40, 0x40)) return false;
        q = ld32(t + owner);
        if (!valid_queue(q) || ld32(q + qState) > ready || !claim(q, t, job)) return false;
    }
    Claims claims{q, &job, 1};
    if (!execute(c, q, job)) return false;
    claims.consumed = 1;
    return true;
}
static bool run(Cpu* c, U q, U batch) {
    if (!batch || !span(c->r[1] - 0x40, 0x40)) return false;
    // Count is the batch size per worker. Drain successive batches while
    // ready. Bound host scratch storage even for a guest count of UINT_MAX.
    std::vector<Job> jobs;
    bool ran = false;
    for (;;) {
        jobs.clear();
        {
            std::lock_guard hold(gate);
            if (!valid_queue(q) || ld32(q + qState) != ready) return ran;
            U i = ld32(q + next);
            const auto n = ld32(q + size), p = ld32(q + buffer);
            const auto limit = std::min({batch, n - i, 4096u});
            jobs.reserve(limit);
            while (i < n && jobs.size() < limit) {
                const auto t = ld32(p + 4*i);
                if (!belongs(t, q)) break;
                if (ld32(t + state) == ready) {
                    Job job;
                    if (!claim(q, t, job)) break;
                    jobs.push_back(job);
                }
                ++i;
            }
            st32(q + next, i);
        }
        if (jobs.empty()) return ran;
        Claims claims{q, jobs.data(), jobs.size()};
        for (const auto& job : jobs) {
            if (!execute(c, q, job)) return false;
            ++claims.consumed;
            ran = true;
        }
    }
}
using Clock = std::chrono::steady_clock;
static Clock::time_point deadline_for(Clock::time_point now, int64_t ns) {
    using namespace std::chrono;
    if (ns <= 0) return now;
    const auto delta = duration_cast<Clock::duration>(nanoseconds(ns));
    return now > Clock::time_point::max() - delta ? Clock::time_point::max() : now + delta;
}
static bool wait(U q, U mask, int64_t ns) {
    if (!(mask & 31)) return false;
    // The timeout is expressed in nanoseconds. Park outside the metadata
    // lock so a worker sharing this emulated core can take its turn.
    using namespace std::chrono;
    const auto deadline = deadline_for(Clock::now(), ns);
    for (;;) {
        {
            std::lock_guard hold(gate);
            if (!valid_queue(q)) return false;
            if (ld32(q + qState) & mask) return true;
        }
        const auto now = steady_clock::now();
        if (now >= deadline) return false;
        threads::park_sleep_until(std::min(deadline, deadline_for(now, 200000)));
    }
}
} // namespace cafe_mp

HLE(coreinit, MPInitTaskQ) {
    using namespace cafe_mp;
    const auto q = arg(c,0), p = arg(c,1), cap = arg(c,2);
    std::lock_guard hold(gate);
    if (!span(q, qBytes) || !array(p, cap) || !separate(q, qBytes, p, cap*4)) return;
    std::memset(mem::ptr(q), 0, qBytes);
    st32(q, q);
    st32(q + qState, initial);
    st32(q + buffer, p);
    st32(q + capacity, cap);
}
HLE(coreinit, MPInitTask) {
    using namespace cafe_mp;
    const auto t = arg(c,0);
    std::lock_guard hold(gate);
    if (!span(t, tBytes)) return;
    st32(t, t);
    st32(t + owner, 0);
    reset_task(t, initial);
    st32(t + func, arg(c,1));
    st32(t + first, arg(c,2));
    st32(t + second, arg(c,3));
    st32(t + user, 0);
}
HLE(coreinit, MPStartTaskQ) {
    using namespace cafe_mp;
    const auto q = arg(c,0);
    std::lock_guard hold(gate);
    const bool start = valid_queue(q) &&
        (ld32(q + qState) == initial || ld32(q + qState) == stopped);
    if (start) st32(q + qState, ready);
    ret(c, start);
}
HLE(coreinit, MPStopTaskQ) {
    using namespace cafe_mp;
    const auto q = arg(c,0);
    std::lock_guard hold(gate);
    const bool stop = valid_queue(q) && ld32(q + qState) == ready;
    if (stop) st32(q + qState, ld32(q + active) ? stopping : stopped);
    ret(c, stop);
}
HLE(coreinit, MPResetTaskQ) {
    std::lock_guard hold(cafe_mp::gate);
    ret(c, cafe_mp::reset(arg(c,0)));
}
HLE(coreinit, MPEnqueTask) {
    std::lock_guard hold(cafe_mp::gate);
    ret(c, cafe_mp::enqueue(arg(c,0), arg(c,1)));
}
HLE(coreinit, MPDequeTask) {
    std::lock_guard hold(cafe_mp::gate);
    ret(c, cafe_mp::dequeue(arg(c,0), 0, 1, true));
}
HLE(coreinit, MPDequeTasks) {
    std::lock_guard hold(cafe_mp::gate);
    ret(c, cafe_mp::dequeue(arg(c,0), arg(c,1), arg(c,2), false));
}
HLE(coreinit, MPRunTask) { ret(c, cafe_mp::run_one(c, arg(c,0))); }
HLE(coreinit, MPRunTasksFromTaskQ) { ret(c, cafe_mp::run(c, arg(c,0), arg(c,1))); }
HLE(coreinit, MPGetTaskUserData) {
    std::lock_guard hold(cafe_mp::gate);
    const auto t = arg(c,0);
    ret(c, cafe_mp::valid_task(t) ? ld32(t + cafe_mp::user) : 0);
}
HLE(coreinit, MPSetTaskUserData) {
    std::lock_guard hold(cafe_mp::gate);
    const auto t = arg(c,0);
    if (cafe_mp::valid_task(t)) st32(t + cafe_mp::user, arg(c,1));
}
HLE(coreinit, MPGetTaskQInfo) {
    using namespace cafe_mp;
    const auto q = arg(c,0), p = arg(c,1);
    std::lock_guard hold(gate);
    if (!valid_queue(q) || !span(p, 20) || !separate(p, 20, q, qBytes)) { ret(c,0); return; }
    st32(p, ld32(q + qState));
    st32(p+4, ld32(q + total));
    st32(p+8, ld32(q + pending));
    st32(p+12, ld32(q + active));
    st32(p+16, ld32(q + done));
    ret(c,1);
}
HLE(coreinit, MPGetTaskInfo) {
    using namespace cafe_mp;
    const auto t = arg(c,0), p = arg(c,1);
    std::lock_guard hold(gate);
    if (!valid_task(t) || !span(p, 20) || !separate(p, 20, t, tBytes)) { ret(c,0); return; }
    st32(p, ld32(t + state));
    st32(p+4, ld32(t + result));
    st32(p+8, ld32(t + core));
    st64(p+12, ld64(t + duration));
    ret(c,1);
}
// A lost guest worker must not block an untimed wait forever. Explicit
// timeouts below retain the caller's full signed 64-bit nanosecond interval.
HLE(coreinit, MPWaitTaskQ) { ret(c, cafe_mp::wait(arg(c,0), arg(c,1), 30000000000LL)); }
HLE(coreinit, MPWaitTaskQWithTimeout) {
    ret(c, cafe_mp::wait(arg(c,0), arg(c,1), int64_t(arg64(c,5))));
}
HLE(coreinit, MPPrintTaskQStats) {
    using namespace cafe_mp;
    const auto q = arg(c,0);
    std::lock_guard hold(gate);
    if (!valid_queue(q)) { ret(c,0); return; }
    LOG("[MP] state=%u tasks=%u ready=%u running=%u finished=%u", ld32(q + qState),
        ld32(q + total), ld32(q + pending), ld32(q + active), ld32(q + done));
    ret(c,1);
}
// Termination is non-destructive. All storage belongs to the caller.
HLE(coreinit, MPTermTask) {
    std::lock_guard hold(cafe_mp::gate);
    ret(c, cafe_mp::valid_task(arg(c,0)));
}
HLE(coreinit, MPTermTaskQ) {
    std::lock_guard hold(cafe_mp::gate);
    ret(c, cafe_mp::valid_queue(arg(c,0)));
}
