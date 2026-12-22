// Thread, clock and synchronization services use threads.cpp's scheduler.
HLE(coreinit, OSIsMainCore) { ret(c, !t_self || t_self->core == 1); }
HLE(coreinit, OSGetStackPointer) { ret(c, c->r[1]); }
HLE(coreinit, OSSwitchStack) {
    const uint32_t previous = c->r[1];
    if (!cafe_coroutine::valid_stack(arg(c, 0))) { ret(c, 0); return; }
    c->r[1] = arg(c, 0);
    ret(c, previous);
}
HLE(coreinit, OSGetSystemTick) { ret(c, uint32_t(timebase::guest_now())); }
HLE(coreinit, OSIsInterruptEnabled) { ret(c, !t_self || !t_self->irq_off); }
HLE(coreinit, OSEnableInterrupts) {
    c->r[3] = 1;
    hle_impl_coreinit_OSRestoreInterrupts(c);
}
HLE(coreinit, OSIsThreadSuspended) {
    auto* thread = host_thread(arg(c, 0));
    if (!thread) { ret(c, 0); return; }
    std::lock_guard<std::mutex> hold(thread->m);
    ret(c, !thread->exited.load() && thread->suspend > 0);
}

// Keep the ordinary entry points responsible for the scheduler objects.
// The named variants supply the optional pointer stored in the guest header.
namespace cafe_sync {
static void named(Cpu* c, uint32_t bytes, unsigned name_index, void (*init)(Cpu*)) {
    const uint32_t p = arg(c, 0), name = arg(c, name_index);
    if (!mapped(p, bytes)) return;
    init(c);
    st32(p + 4, name);
}
static void alarm_queue(uint32_t p, uint32_t name) {
    if (!mapped(p, 0x24)) return;
    std::memset(mem::ptr(p), 0, 0x24);
    st32(p, 0x614c6d51);
    st32(p + 4, name);
    st32(p + 0x14, p);
}
}
HLE(coreinit, OSInitMutexEx) { cafe_sync::named(c, 0x2c, 1, hle_impl_coreinit_OSInitMutex); }
HLE(coreinit, OSInitEventEx) { cafe_sync::named(c, 0x24, 3, hle_impl_coreinit_OSInitEvent); }
HLE(coreinit, OSInitCondEx) { cafe_sync::named(c, 0x1c, 1, hle_impl_coreinit_OSInitCond); }
HLE(coreinit, OSInitSemaphoreEx) { cafe_sync::named(c, 0x20, 2, hle_impl_coreinit_OSInitSemaphore); }
HLE(coreinit, OSInitThreadQueueEx) {
    const uint32_t p = arg(c, 0);
    if (!cafe_sync::mapped(p, 0x10)) return;
    std::memset(mem::ptr(p), 0, 0x10);
    st32(p + 8, arg(c, 1));
    hle_impl_coreinit_OSInitThreadQueue(c);
}
HLE(coreinit, OSCreateAlarmEx) { cafe_sync::named(c, 0x58, 1, hle_impl_coreinit_OSCreateAlarm); }
HLE(coreinit, OSSetAlarmTag) {
    if (cafe_sync::mapped(arg(c, 0), 0x58)) st32(arg(c, 0) + 0x10, arg(c, 1));
}
HLE(coreinit, OSInitAlarmQueue) { cafe_sync::alarm_queue(arg(c, 0), 0); }
HLE(coreinit, OSInitAlarmQueueEx) { cafe_sync::alarm_queue(arg(c, 0), arg(c, 1)); }

namespace cafe_watch {
static std::mutex gate;
static void reset(Cpu* c, bool init) {
    const uint32_t p = arg(c, 0);
    if (!cafe_sync::mapped(p, 0x40)) return;
    std::lock_guard<std::mutex> hold(gate);
    if (init) {
        std::memset(mem::ptr(p), 0, 0x10);
        st32(p + 0x10, arg(c, 1));
    }
    std::memset(mem::ptr(p + 0x14), 0, 0x2c);
    st64(p + 0x20, INT64_MAX);
}
static uint64_t elapsed(uint32_t p) {
    const uint64_t start = ld64(p + 0x30), now = timebase::guest_now();
    return now >= start ? now - start : 0;
}
static uint64_t total(uint32_t p) {
    return ld64(p + 0x18) + (ld32(p + 0x38) ? elapsed(p) : 0);
}
}
HLE(coreinit, OSInitStopwatch) { cafe_watch::reset(c, true); }
HLE(coreinit, OSResetStopwatch) { cafe_watch::reset(c, false); }
HLE(coreinit, OSStartStopwatch) {
    const uint32_t p = arg(c, 0);
    if (!cafe_sync::mapped(p, 0x40)) return;
    std::lock_guard<std::mutex> hold(cafe_watch::gate);
    st64(p + 0x30, timebase::guest_now());
    st32(p + 0x38, 1);
}
HLE(coreinit, OSStopStopwatch) {
    const uint32_t p = arg(c, 0);
    if (!cafe_sync::mapped(p, 0x40)) return;
    std::lock_guard<std::mutex> hold(cafe_watch::gate);
    if (!ld32(p + 0x38)) return;
    const uint64_t delta = cafe_watch::elapsed(p);
    st32(p + 0x38, 0);
    st32(p + 0x14, ld32(p + 0x14) + 1);
    st64(p + 0x18, ld64(p + 0x18) + delta);
    st64(p + 0x20, std::min(ld64(p + 0x20), delta));
    st64(p + 0x28, std::max(ld64(p + 0x28), delta));
}
HLE(coreinit, OSCheckStopwatch) {
    const uint32_t p = arg(c, 0);
    std::lock_guard<std::mutex> hold(cafe_watch::gate);
    ret64(c, cafe_sync::mapped(p, 0x40) ? cafe_watch::total(p) : 0);
}
HLE(coreinit, OSDumpStopwatch) {
    const uint32_t p = arg(c, 0);
    if (!cafe_sync::mapped(p, 0x40)) return;
    std::lock_guard<std::mutex> hold(cafe_watch::gate);
    LOG("[stopwatch %08X] hits=%u ticks=%llu min=%llu max=%llu", p, ld32(p + 0x14),
        (unsigned long long)cafe_watch::total(p),
        (unsigned long long)(ld32(p + 0x14) ? ld64(p + 0x20) : 0),
        (unsigned long long)ld64(p + 0x28));
}

// On one emulated core a busy host spin would starve the thread owning
// the lock. Sleep without owning the core or the lock protecting the image.
namespace cafe_spin {
static std::mutex gate;
static std::condition_variable changed;
enum class Wait { forever, once, timed };
static void acquire(Cpu* c, bool mask, Wait mode) {
    const uint32_t p = arg(c, 0), self = threads::current_thread();
    if (!self || !cafe_sync::mapped(p, 16)) { ret(c, 0); return; }
    if (!mask) hle_impl_coreinit_OSTestThreadCancel(c);
    using Clock = std::chrono::steady_clock;
    const auto now = Clock::now();
    const auto ns = std::chrono::nanoseconds(int64_t(arg64(c, 5)));
    const auto deadline = ns <= ns.zero() ? now :
        ns >= Clock::time_point::max() - now ? Clock::time_point::max() : now + ns;
    std::unique_lock<std::mutex> lock(gate);
    if (ld32(p) == self) {
        const auto depth = ld32(p + 8);
        if (depth != UINT32_MAX) st32(p + 8, depth + 1);
        ret(c, depth != UINT32_MAX);
        return;
    }
    while (ld32(p)) {
        if (mode == Wait::once || (mode == Wait::timed && Clock::now() >= deadline)) {
            ret(c, 0);
            return;
        }
        lock.unlock();
        {
            BlockingScope block;
            lock.lock();
            const auto free = [p] { return ld32(p) == 0; };
            if (mode == Wait::timed) changed.wait_until(lock, deadline, free);
            else changed.wait(lock, free);
            lock.unlock();
        }
        if (!mask) hle_impl_coreinit_OSTestThreadCancel(c);
        lock.lock();
    }
    st32(p, self);
    st32(p + 8, 0);
    if (mask && t_self) {
        st32(p + 12, !t_self->irq_off);
        t_self->irq_off = 1;
    }
    ret(c, 1);
}
static void release(Cpu* c, bool mask) {
    const uint32_t p = arg(c, 0), self = threads::current_thread();
    if (!self || !cafe_sync::mapped(p, 16)) { ret(c, 0); return; }
    std::unique_lock<std::mutex> lock(gate);
    if (ld32(p) != self) { ret(c, 0); return; }
    const auto depth = ld32(p + 8);
    if (depth) { st32(p + 8, depth - 1); ret(c, 1); return; }
    const uint32_t restore = ld32(p + 12);
    st32(p, 0);
    lock.unlock();
    changed.notify_all();
    if (mask && restore) hle_impl_coreinit_OSEnableInterrupts(c);
    if (!mask) hle_impl_coreinit_OSTestThreadCancel(c);
    ret(c, 1);
}
}
HLE(coreinit, OSInitSpinLock) {
    const uint32_t p = arg(c, 0);
    if (!cafe_sync::mapped(p, 16)) return;
    std::lock_guard<std::mutex> hold(cafe_spin::gate);
    std::memset(mem::ptr(p), 0, 16);
    cafe_spin::changed.notify_all();
}
HLE(coreinit, OSAcquireSpinLock) { cafe_spin::acquire(c, false, cafe_spin::Wait::forever); }
HLE(coreinit, OSTryAcquireSpinLock) { cafe_spin::acquire(c, false, cafe_spin::Wait::once); }
HLE(coreinit, OSTryAcquireSpinLockWithTimeout) { cafe_spin::acquire(c, false, cafe_spin::Wait::timed); }
HLE(coreinit, OSReleaseSpinLock) { cafe_spin::release(c, false); }
HLE(coreinit, OSUninterruptibleSpinLock_Acquire) { cafe_spin::acquire(c, true, cafe_spin::Wait::forever); }
HLE(coreinit, OSUninterruptibleSpinLock_TryAcquire) { cafe_spin::acquire(c, true, cafe_spin::Wait::once); }
HLE(coreinit, OSUninterruptibleSpinLock_TryAcquireWithTimeout) { cafe_spin::acquire(c, true, cafe_spin::Wait::timed); }
HLE(coreinit, OSUninterruptibleSpinLock_Release) { cafe_spin::release(c, true); }
