// Included in threads.cpp only in the generic runtime. Use its scheduler and
// object tables so a blocked call gives up the emulated core to its producer.
namespace cafe_sync {
struct Semaphore {
    std::mutex lock;
    std::condition_variable cv;
    int32_t count = 0;
};
struct Condition {
    std::mutex lock;
    std::condition_variable cv;
    uint64_t generation = 0;
};
static ObjTable<Semaphore> semaphores;
static ObjTable<Condition> conditions;

static void init_waitable(uint32_t address, uint32_t size, uint32_t tag) {
    std::memset(mem::ptr(address), 0, size);
    st32(address, tag);
    st32(address + size - 8, address);  // OSThreadQueue.parent
}

static void take_semaphore(Cpu* c, bool wait) {
    const uint32_t address = arg(c, 0);
    if (!mapped(address, 0x20)) { ret(c, 0); return; }
    auto* sem = semaphores.get(address);
    std::unique_lock<std::mutex> lk(sem->lock);
    if (wait)
        park_wait(lk, sem->cv, [&] { return sem->count > 0; }, W_SEMAPHORE, address);
    const int32_t previous = sem->count;
    if (previous > 0) st32(address + 0x0C, uint32_t(--sem->count));
    ret(c, uint32_t(previous));
}
}

HLE(coreinit, OSInitSemaphore) {
    const uint32_t address = arg(c, 0);
    if (!cafe_sync::mapped(address, 0x20)) return;
    auto* sem = cafe_sync::semaphores.get(address);
    {
        std::lock_guard<std::mutex> hold(sem->lock);
        cafe_sync::init_waitable(address, 0x20, 0x73506852);
        sem->count = int32_t(arg(c, 1));
        st32(address + 0x0C, uint32_t(sem->count));
    }
    sem->cv.notify_all();
}

HLE(coreinit, OSGetSemaphoreCount) {
    const uint32_t address = arg(c, 0);
    if (!cafe_sync::mapped(address, 0x20)) { ret(c, 0); return; }
    auto* sem = cafe_sync::semaphores.get(address);
    std::lock_guard<std::mutex> hold(sem->lock);
    ret(c, uint32_t(sem->count));
}

HLE(coreinit, OSSignalSemaphore) {
    const uint32_t address = arg(c, 0);
    if (!cafe_sync::mapped(address, 0x20)) { ret(c, 0); return; }
    auto* sem = cafe_sync::semaphores.get(address);
    {
        std::lock_guard<std::mutex> hold(sem->lock);
        const uint32_t previous = uint32_t(sem->count);
        sem->count = int32_t(previous + 1u);
        st32(address + 0x0C, uint32_t(sem->count));
        ret(c, previous);
    }
    sem->cv.notify_all();
}
HLE(coreinit, OSWaitSemaphore) { cafe_sync::take_semaphore(c, true); }
HLE(coreinit, OSTryWaitSemaphore) { cafe_sync::take_semaphore(c, false); }

HLE(coreinit, OSInitCond) {
    const uint32_t address = arg(c, 0);
    if (!cafe_sync::mapped(address, 0x1C)) return;
    auto* condition = cafe_sync::conditions.get(address);
    std::lock_guard<std::mutex> hold(condition->lock);
    cafe_sync::init_waitable(address, 0x1C, 0x634E6456);
}

HLE(coreinit, OSSignalCond) {
    const uint32_t address = arg(c, 0);
    if (!cafe_sync::mapped(address, 0x1C)) return;
    auto* condition = cafe_sync::conditions.get(address);
    {
        std::lock_guard<std::mutex> hold(condition->lock);
        ++condition->generation;
    }
    condition->cv.notify_all();
}

HLE(coreinit, OSWaitCond) {
    const uint32_t address = arg(c, 0), mutex = arg(c, 1);
    if (!cafe_sync::mapped(address, 0x1C) || !cafe_sync::mapped(mutex, 0x2C)) return;
    auto* condition = cafe_sync::conditions.get(address);
    auto* mx = g_mutexes.get(mutex);
    // Snapshot while the mutex is still ours. A signal in the interval
    // between unlocking and parking must not be lost or stored as a token.
    std::unique_lock<std::mutex> lk(condition->lock);
    const auto generation = condition->generation;
    int depth;
    bool wake;
    {
        std::lock_guard<std::mutex> hold(mx->m);
        if (mx->owner != mutex_self(c) || mx->count <= 0) return;
        depth = mx->count;
        cafe_owned::forget(mx);
        mx->owner = nullptr;
        mx->count = 0;
        mutex_publish(mutex, *mx);
        wake = mx->waiters != 0;
    }
    if (wake) mx->cv.notify_one();
    park_wait(lk, condition->cv, [&] { return generation != condition->generation; }, W_COND, address);
    lk.unlock();
    mutex_lock(c, mutex, true, depth);
}

HLE(coreinit, OSGetThreadAffinity) {
    const uint32_t t = arg(c, 0);
    ret(c, cafe_sync::mapped(t, osthread::kSize) ? ld32(t + osthread::kAffinity) & 7u : 0u);
}

HLE(coreinit, OSGetThreadName) {
    const uint32_t t = arg(c, 0);
    // The guest owns the string. Its address, not a host-side copy, is the ABI.
    ret(c, cafe_sync::mapped(t, osthread::kSize) ? ld32(t + osthread::kName) : 0u);
}

HLE(coreinit, OSRunThread) {
    const uint32_t t = arg(c, 0), entry = arg(c, 1);
    auto* ht = host_thread(t);
    if (!ht || ht == t_self || ht->service || ht->is_main || !ht->initialized.load() ||
        !entry || (entry & 3) || !dispatch::lookup(entry) || !cafe_sync::mapped(t, osthread::kSize)) {
        ret(c, 0);
        return;
    }
    {
        std::unique_lock<std::mutex> hold(ht->m);
        // A suspended first job is still live. Only inactive or finished
        // workers can run again. Keep the name, priority, affinity and stack.
        if (!ht->initialized.load() || !ht->exited.load() || ht->deallocating) { ret(c, 0); return; }
        const uint32_t top = ld32(t + osthread::kStackBase), bottom = ld32(t + osthread::kStackEnd);
        if (top <= bottom || top - bottom < 0x70 || !cafe_sync::mapped(bottom, top - bottom) ||
            (ht->stack_bounds_valid && (top != ht->stack_top || bottom != ht->stack_bottom))) {
            ret(c, 0);
            return;
        }
        const uint32_t old_entry = ht->entry;
        const uint32_t old_cleanup = ld32(t + osthread::kCleanup);
        const uint8_t old_state = ld8(t + osthread::kState);
        init_cpu(ht->cpu, top);
        ht->cpu.thread = ht;
        ht->cpu.core = ht->core;
        ht->entry = entry;
        ht->argc = arg(c, 2);
        ht->argv = arg(c, 3);
        ht->irq_off = 0;
        ht->wait_kind = W_NONE;
        ht->wait_obj = 0;
        ht->woken = ht->has_target = false;
        ht->cancelRequested = false;
        ht->cancelDisabled = false;
        ht->schedulerDepth = 0;
        st32(t + 0x5d4, 0);
        ht->suspendRequested = false;
        ht->suspend = 0;
        ht->started = true;
        ht->exited = false;
        st32(t + osthread::kEntry, entry);
        st32(t + osthread::kCleanup, 0);  // Per run, even on a reused host worker.
        st32(t + 0x5d0, ht->deallocator);
        st32(t + osthread::kSuspend, 0);
        st32(t + osthread::kExitValue, 0);
        st8(t + osthread::kState, osthread::READY);
#if defined(NEXO_GENERIC) && defined(__SWITCH__)
        const bool reuse = worker_stacks::claim(ht);
#else
        constexpr bool reuse = false;
#endif
        if (!reuse && !start_host_thread(ht)) {
            // Leave any previous exit value joinable if host resources ran out.
            ht->entry = old_entry;
            ht->exited = true;
            st32(t + osthread::kEntry, old_entry);
            st32(t + osthread::kCleanup, old_cleanup);
            st32(t + osthread::kExitValue, ht->exit_value);
            st8(t + osthread::kState, old_state);
#if defined(NEXO_GENERIC) && defined(__SWITCH__)
            // Release the guest core so other jobs can finish and free stacks.
            // The caller still receives failure and owns any subsequent retry.
            hold.unlock();
            if(worker_stacks::retry_ms){
                threads::park_sleep_until(std::chrono::steady_clock::now()+std::chrono::milliseconds(worker_stacks::retry_ms));
                worker_stacks::reap();
            }
#endif
            ret(c, 0);
            return;
        }
        ht->exit_value = 0;
        ht->joined = false;
        ++ht->run_id;
#if defined(NEXO_GENERIC) && defined(__SWITCH__)
        worker_stacks::started(reuse);
#endif
    }
    ht->cv.notify_all();
    ret(c, 1);
}

HLE(coreinit, OSIsThreadTerminated) {
    auto* ht = host_thread(arg(c, 0));
    ret(c, !ht || ht->exited.load(std::memory_order_acquire));
}

HLE(coreinit, OSSetThreadCleanupCallback) {
    const uint32_t t = arg(c, 0), fn = arg(c, 1);
    auto* ht = host_thread(t);
    if (!ht || !cafe_sync::mapped(t, osthread::kSize)) { ret(c, 0); return; }
    std::lock_guard<std::mutex> hold(ht->m);
    if (!ht->initialized.load()) return ret(c, 0);
    const auto old = ld32(t + osthread::kCleanup);
    if (!fn || (!(fn & 3) && dispatch::lookup(fn))) st32(t + osthread::kCleanup, fn);
    ret(c, old);
}

HLE(coreinit, OSTestThreadCancel) {
    if (t_self && !t_self->service && !t_self->cleaning.load() &&
        !t_self->cancelDisabled.load() && t_self->cancelRequested.load())
        throw GuestExit{UINT32_MAX};
}

HLE(coreinit, OSCancelThread) {
    auto* ht = host_thread(arg(c, 0));
    if (!ht || ht->service) return;
    {
        std::lock_guard<std::mutex> guard(ht->m);
        if (ht->exited.load() || ht->cleaning.load()) return;
        ht->cancelRequested.store(true);
        ht->suspend = 0;
        ht->suspendRequested.store(false);
        st32(ht->guest + osthread::kSuspend, 0);
        if (!ht->started.load()) {
            ht->exit_value = UINT32_MAX;
            st32(ht->guest + osthread::kExitValue, ht->exit_value);
            st8(ht->guest + osthread::kState, ht->detached ? osthread::NONE : osthread::MORIBUND);
            ht->exited.store(true, std::memory_order_release);
            if (ht->detached) cafe_deallocation::enqueue(ht);
        }
    }
    ht->cv.notify_all();
    if (ht == t_self && !ht->cancelDisabled.load()) throw GuestExit{UINT32_MAX};
}

HLE(coreinit, OSSuspendThread) {
    auto* ht = host_thread(arg(c, 0));
    if (!ht || ht->service) { ret(c, UINT32_MAX); return; }
    {
        std::lock_guard<std::mutex> guard(ht->m);
        if (ht->exited.load() || ht->cancelRequested.load() || ht->suspend == INT32_MAX) {
            ret(c, UINT32_MAX);
            return;
        }
        ret(c, uint32_t(ht->suspend++));
        st32(ht->guest + osthread::kSuspend, ht->suspend);
        ht->suspendRequested.store(true, std::memory_order_release);
        __atomic_store_n(&ht->cpu.preempt, 1, __ATOMIC_RELAXED);
    }
    if (ht == t_self) {
        core_release(ht);
        core_acquire(ht);
        if (ht->cancelRequested.load() && !ht->cancelDisabled.load()) throw GuestExit{UINT32_MAX};
    }
}

// The caller owns the guest scheduler lock. Only request suspension here.
// The preempt hook runs after the caller releases the lock, so suspending
// oneself cannot leave the scheduler locked while waiting for a resumer.
HLE(coreinit, __OSSuspendThreadNolock) {
    auto* ht = host_thread(arg(c, 0));
    if (!ht || ht->service) return;
    std::lock_guard<std::mutex> guard(ht->m);
    if (ht->exited.load() || ht->cancelRequested.load() || ht->suspend == INT32_MAX) return;
    st32(ht->guest + osthread::kSuspend, ++ht->suspend);
    ht->suspendRequested.store(true, std::memory_order_release);
    __atomic_store_n(&ht->cpu.preempt, 1, __ATOMIC_RELAXED);
}

HLE(coreinit, OSDetachThread) {
    HostThread* ht = host_thread(arg(c, 0));
    if (!ht || ht->service) return;
    {
        std::lock_guard<std::mutex> hold(ht->m);
        if (ht->joined || ht->detached) return;
        ht->detached = true;
        st8(ht->guest + osthread::kAttr, ld8(ht->guest + osthread::kAttr) | 8);
        if (ht->exited.load()) {
            st8(ht->guest + osthread::kState, osthread::NONE);
            cafe_deallocation::enqueue(ht);
        }
    }
    ht->cv.notify_all();
}

HLE(coreinit, OSSetThreadPriority) {
    HostThread* ht = host_thread(arg(c, 0));
    const uint32_t priority = arg(c, 1);
    if (!ht || ht->service || priority > 31) { ret(c, 0); return; }
    {
        std::lock_guard<std::mutex> hold(ht->m);
        if (ht->exited.load()) { ret(c, 0); return; }
        ht->prio = int(priority) + ht->priority_band;
        st32(ht->guest + osthread::kBasePrio, priority);
        st32(ht->guest + osthread::kEffPrio, priority);
    }
    // Affinity can change while a thread waits. Re-evaluate the queues
    // individually without taking another scheduler or thread lock.
    for (auto& core : g_sched) {
        std::lock_guard<std::mutex> hold(core.m);
        auto* next = best_ready(core);
        if (!next) continue;
        if (!core.owner) next->sched_cv.notify_one();
        else if (next->prio < core.owner->prio)
            __atomic_store_n(&core.owner->cpu.preempt, 1, __ATOMIC_RELAXED);
    }
    ret(c, 1);
}

HLE(coreinit, OSGetDefaultThread) {
    const auto core = arg(c, 0);
    if (core >= 3) { ret(c, 0); return; }
    // The title runs on the main core's default thread. Secondary default
    // threads are idle until explicitly passed to OSRunThread. Create a
    // real reusable OSThread and stack only when requested.
    if (core == 1) {
        std::lock_guard<std::mutex> hold(g_threads_mutex);
        for (auto [addr, thread] : g_threads) {
            if (thread->is_main) { ret(c, addr); return; }
        }
        ret(c, 0);
        return;
    }
    static std::mutex gate;
    static uint32_t defaults[3]{};
    std::lock_guard<std::mutex> hold(gate);
    auto& p = defaults[core];
    if (!p) {
        constexpr uint32_t bytes = 0x4000;
        const auto stack = mem::runtime_alloc(bytes + osthread::kSize, 16);
        p = stack + bytes;
        if (!create_thread(p, 0, 0, 0, p, bytes, 16, 1u << core)) p = 0;
    }
    ret(c, p);
}

HLE(coreinit, OSGetSystemMessageQueue) {
    // Stable across calls and shared by every guest thread. This is the same
    // queue used by OSSendMessage and OSReceiveMessage, initially empty.
    static const uint32_t address = [] {
        constexpr uint32_t capacity = 16;
        constexpr uint32_t bytes = 0x40 + 16 * capacity;
        const uint32_t q = mem::runtime_alloc(bytes, 16);
        if (!cafe_sync::mapped(q, bytes)) return uint32_t(0);
        auto* queue = g_queues.get(q);
        std::lock_guard<std::mutex> hold(queue->m);
        queue->capacity = capacity;
        queue->msgs.reset(capacity);
        queue->systemAddress = q;
        std::memset(mem::ptr(q), 0, bytes);
        st32(q, 0x6D536751);
        st32(q + 0x14, q);
        st32(q + 0x24, q);
        st32(q + 0x2C, q + 0x40);
        st32(q + 0x30, capacity);
        return q;
    }();
    ret(c, address);
}

HLE(coreinit, OSGetDefaultAppIOQueue) {
    // Each core owns a separate queue. Applications may use the returned
    // handle with the same send, peek and receive functions as other queues.
    static std::mutex gate;
    static uint32_t queues[3]{};
    const auto core = threads::current_core();
    if (core < 0 || core >= 3) { ret(c, 0); return; }
    std::lock_guard<std::mutex> hold(gate);
    auto& q = queues[core];
    if (!q) {
        constexpr uint32_t capacity = 256;
        const auto p = mem::runtime_alloc(0x40 + 16 * capacity, 16);
        Cpu input{};
        input.r[3] = p;
        input.r[4] = p + 0x40;
        input.r[5] = capacity;
        init_message_queue(&input, 0);
        q = p;
    }
    ret(c, q);
}

HLE(coreinit, OSCancelAlarms) {
    const uint32_t group = arg(c, 0);
    std::lock_guard<std::mutex> hold(g_alarm_mutex);
    for (auto it = g_alarm_queue.begin(); it != g_alarm_queue.end();) {
        const auto& alarm = it->second;
        auto active = g_alarm_serial.find(alarm.guest);
        if (active == g_alarm_serial.end() || active->second != alarm.serial) {
            it = g_alarm_queue.erase(it);  // stale entry, guest may already have reused the memory
        } else if (cafe_sync::mapped(alarm.guest, 0x58) && ld32(alarm.guest + 0x10) == group) {
            active->second = 0;
            it = g_alarm_queue.erase(it);
        } else ++it;
    }
    g_alarm_cv.notify_all();
    g_tick.notify();
}

namespace cafe_calendar {
static int64_t seconds_from_2000(uint32_t p) {
    const auto field = [p](unsigned i) { return int64_t(int32_t(ld32(p + i * 4))); };
    // Calendar fields are local time since 2000, with a zero-based month.
    // Allow normalisation across year and day boundaries without a host TZ.
    const int64_t month = field(4);
    const int64_t yearDelta = month / 12 - (month % 12 < 0);
    const int64_t days = os_time::days_from_2000(field(5) + yearDelta, int(month - 12 * yearDelta + 1), 1)
                       + field(3) - 1;
    return days * os_time::kSecondsPerDay + field(2) * 3600 + field(1) * 60 + field(0);
}
}
// Cafe returns unsigned 32-bit seconds since 1970. Use the broken-down
// date directly, ignoring the host time zone and the redundant day fields.
HLE(coreinit, __OSCalendarTimeToPOSIXTime) {
    const uint32_t p = arg(c, 0);
    if (!cafe_sync::mapped(p, 40)) return ret(c, 0);
    ret(c, uint32_t(cafe_calendar::seconds_from_2000(p) + os_time::kUnixTo2000));
}
HLE(coreinit, OSCalendarTimeToTicks) {
    const uint32_t p = arg(c, 0);
    if (!cafe_sync::mapped(p, 40)) { ret64(c, 0); return; }
    const __int128 seconds = cafe_calendar::seconds_from_2000(p);
    const __int128 micros = int64_t(int32_t(ld32(p + 32))) * 1000 + int32_t(ld32(p + 36));
    const __int128 ticks = seconds * os_time::kTicksPerSec + micros * os_time::kTicksPerSec / 1000000;
    ret64(c, uint64_t(std::clamp<__int128>(ticks, INT64_MIN, INT64_MAX)));
}
