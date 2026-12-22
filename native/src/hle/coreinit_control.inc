// Scheduling controls affect only the caller's guest thread. Unlike
// OSDisableInterrupts, these may be nested and leave the interrupt bit alone.
HLE(coreinit, __OSDisableScheduler) {
    if (t_self && t_self->schedulerDepth != UINT32_MAX) ++t_self->schedulerDepth;
}
HLE(coreinit, __OSEnableScheduler) {
    if (t_self && t_self->schedulerDepth && !--t_self->schedulerDepth &&
        t_self->holds_core && !t_self->schedulerLocked && !t_self->irq_off &&
        t_self->cpu.preempt) ppc_preempt(c);
}
namespace cafe_scheduler {
static bool acquire(uint32_t id, bool wait) {
    if (!t_self || t_self->exited.load()) return false;
    std::unique_lock<std::mutex> hold(gate);
    if (owner == t_self || (owner && !wait)) return false;
    if (owner) park_wait(hold, changed, [] { return owner == nullptr; }, W_COND, id);
    owner = t_self;
    token = id;
    t_self->schedulerLocked = true;
    return true;
}
}
HLE(coreinit, __OSLockScheduler) { cafe_scheduler::acquire(arg(c, 0), true); }
// Synchronize with updates to the scheduler lock without changing ownership.
HLE(coreinit, __OSTouchSchedulerLock) {
    std::lock_guard<std::mutex> hold(cafe_scheduler::gate);
}
HLE(coreinit, OSCoherencyBarrier) { std::atomic_thread_fence(std::memory_order_seq_cst); }
HLE(coreinit, __OSTryLockScheduler) { ret(c, cafe_scheduler::acquire(arg(c, 0), false)); }
HLE(coreinit, OSIsSchedulerLocked) {
    std::lock_guard<std::mutex> hold(cafe_scheduler::gate);
    ret(c, cafe_scheduler::owner && (!arg(c, 0) || cafe_scheduler::token == arg(c, 0)));
}
HLE(coreinit, __OSUnlockScheduler) {
    if (cafe_scheduler::release(t_self) && !t_self->schedulerDepth && t_self->holds_core &&
        !t_self->irq_off && t_self->cpu.preempt) ppc_preempt(c);
}
HLE(coreinit, OSSetThreadCancelState) {
    if (!t_self || t_self->service || !cafe_sync::mapped(t_self->guest, 0x6a0)) {
        ret(c, 0);
        return;
    }
    const bool disabled = !arg(c, 0);
    const auto p = t_self->guest + 0x5d4;
    st32(p, (ld32(p) & ~1u) | uint32_t(disabled));
    ret(c, !t_self->cancelDisabled.exchange(disabled));
}
HLE(coreinit, OSSetThreadRunQuantum) {
    const auto p = arg(c, 0), us = arg(c, 1);
    auto* t = host_thread(p);
    if (!t || t->service || (us && us < 10) || us > 0xfffff || !cafe_sync::mapped(p, 0x6a0)) {
        ret(c, 0);
        return;
    }
    std::lock_guard<std::mutex> hold(t->m);
    st64(p + 0x5f8, timebase::kTicksPerSec * us / 1000000);
    t->quantumUs.store(us);
    ret(c, 1);
}

namespace cafe_stack {
enum class Request { Mark, Inspect, Clear };
static void usage(Cpu* c, Request op) {
    const auto p = arg(c, 0);
    auto* t = p ? host_thread(p) : t_self;
    if (!t || t->service || !cafe_sync::mapped(t->guest, 0x6a0)) {
        ret(c, op == Request::Inspect ? UINT32_MAX : 0);
        return;
    }
    std::lock_guard<std::mutex> hold(t->m);
    const auto attr = t->guest + 0x325;
    if (op == Request::Clear) {
        st8(attr, ld8(attr) & ~0x20u);
        return;
    }
    // Never paint a running peer's stack. Use the creation-time bounds
    // instead of trusting mutable pointers in the guest OSThread.
    const auto base = t->stack_bottom, top = t->stack_top;
    if (!t->stack_bounds_valid || ((base | top) & 3) || uint64_t(base) + 4 >= top ||
        !cafe_sync::mapped(base, top - base) ||
        (t != t_self && t->started.load() && !t->exited.load()) ||
        (base < t->guest + 0x6a0 && t->guest < top)) {
        ret(c, op == Request::Inspect ? UINT32_MAX : 0);
        return;
    }
    // The first word belongs to the stack sentinel.
    if (op == Request::Inspect) {
        auto q = base + 4;
        while (q < top && ld32(q) == 0xfefefefe) q += 4;
        ret(c, top - q);
        return;
    }
    const auto sp = t == t_self ? c->r[1] : t->cpu.r[1];
    if ((p && t == t_self) || (sp & 3) || sp < base + 4 || sp > top || t->exited.load()) {
        ret(c, 0);
        return;
    }
    memset(mem::ptr(base + 4), 0xfe, sp - base - 4);
    st8(attr, ld8(attr) | 0x20);
    ret(c, 1);
}
}
HLE(coreinit, OSSetThreadStackUsage) { cafe_stack::usage(c, cafe_stack::Request::Mark); }
HLE(coreinit, OSCheckThreadStackUsage) { cafe_stack::usage(c, cafe_stack::Request::Inspect); }
HLE(coreinit, OSClearThreadStackUsage) { cafe_stack::usage(c, cafe_stack::Request::Clear); }
