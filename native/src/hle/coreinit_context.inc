// Fast mutexes use the same physical owner and count offsets as OSMutex,
// but their queue has no parent field. Both kinds participate in park_wait.
HLE(coreinit, OSFastMutex_Init) {
    const auto p = arg(c, 0);
    if (!cafe_sync::mapped(p, 0x2c)) return;
    hle_impl_coreinit_OSInitMutexEx(c);
    st32(p, 0x664d7458);
    st32(p + 0x14, 0);
}
HLE(coreinit, OSFastMutex_Lock) {
    if (cafe_sync::mapped(arg(c, 0), 0x2c)) mutex_lock(c, arg(c, 0), true);
}
HLE(coreinit, OSFastMutex_TryLock) {
    ret(c, cafe_sync::mapped(arg(c, 0), 0x2c) && mutex_trylock(c, arg(c, 0), true));
}
HLE(coreinit, OSFastMutex_Unlock) {
    if (cafe_sync::mapped(arg(c, 0), 0x2c)) mutex_unlock(arg(c, 0), c);
}
HLE(coreinit, OSFastCond_Init) {
    if (!cafe_sync::mapped(arg(c, 0), 0x1c)) return;
    hle_impl_coreinit_OSInitCondEx(c);
    st32(arg(c, 0), 0x664e6456);
}
HLE(coreinit, OSFastCond_Signal) { hle_impl_coreinit_OSSignalCond(c); }
HLE(coreinit, OSFastCond_Wait) { hle_impl_coreinit_OSWaitCond(c); }
HLE(coreinit, OSWakeupThread) {
    if (cafe_sync::mapped(arg(c, 0), 0x10)) os_wakeup_thread_queue(arg(c, 0));
}
HLE(coreinit, OSWaitAlarm) {
    const auto p = arg(c, 0);
    if (!cafe_sync::mapped(p, 0x58)) { ret(c, 0); return; }
    std::unique_lock<std::mutex> hold(g_alarm_mutex);
    const auto it = g_alarm_serial.find(p);
    if (it == g_alarm_serial.end() || !it->second) { ret(c, 0); return; }
    const auto armed = it->second, fired = g_alarm_fired[p];
    park_wait(hold, g_alarm_cv, [&] {
        return g_alarm_serial[p] != armed || g_alarm_fired[p] != fired;
    }, W_SLEEPQ, p);
    ret(c, g_alarm_fired[p] != fired);
}
namespace cafe_context {
// Callback slots in the WUT OSThread layout. The system mode queries
// the effective handler, taking thread overrides before global defaults.
static void exception(Cpu* c, uint32_t mode, uint32_t kind, uint32_t fn) {
    static std::mutex gate;
    static uint32_t global[12][3]{};
    const uint32_t offset = kind == 2 ? 0x630 : kind == 3 ? 0x63c : kind == 5 ? 0x680 :
                            kind == 6 ? 0x648 : kind == 11 ? 0x654 : 0;
    if (!offset || mode > 4 || !t_self || t_self->core >= 3) { ret(c, 0); return; }
    const auto core = t_self->core;
    const auto thread = t_self->guest;
    const bool local = mode == 0 || mode == 1 || mode == 3;
    if (local && !cafe_sync::mapped(thread, 0x6a0)) { ret(c, 0); return; }
    std::lock_guard<std::mutex> hold(gate);
    const auto prior = local ? ld32(thread + offset + 4 * core) : global[kind][core];
    ret(c, mode == 0 && !prior ? global[kind][core] : prior);
    if (!mode || (fn && ((fn & 3) || !dispatch::lookup(fn)))) return;
    for (uint32_t i = 0; i < 3; ++i) {
        if (mode < 3 && i != core) continue;
        if (local) st32(thread + offset + 4 * i, fn);
        else global[kind][i] = fn;
    }
}
constexpr uint64_t tag = 0x4f53436f6e747874ull;
struct Current {
    HostThread* owner = nullptr;
    uint64_t run = 0;
    uint32_t guest = 0;
};
static thread_local Current current;
static uint32_t address() {
    if (current.guest && current.owner == t_self && (!t_self || current.run == t_self->run_id))
        return current.guest;
    return threads::current_thread();
}
// Guest elapsed-cycle model for the four programmable counters. The
// Espresso time base runs at 1/20 of the virtual CPU rate. Sample at
// register boundaries, never poll or configure a physical host counter.
// Unsupported cache and bus selectors retain their seed.
struct Monitor {
    HostThread* owner = nullptr;
    uint64_t run = 0, ticks = 0;
    uint32_t image = 0;
};
static thread_local Monitor monitor;
static void monitor_start(uint32_t p) {
    monitor = {t_self, t_self ? t_self->run_id : 0, timebase::guest_now(), p};
}
static void monitor_update(uint32_t p) {
    if (!p || monitor.image != p || monitor.owner != t_self ||
        (t_self && monitor.run != t_self->run_id)) {
        monitor_start(p);
        return;
    }
    const uint64_t now = timebase::guest_now(), before = monitor.ticks;
    monitor.ticks = now;
    if (now <= before || !cafe_sync::mapped(p, 0x320)) return;
    const auto mmcr0 = ld32(p + 0x318), mmcr1 = ld32(p + 0x31c);
    // PowerPC 750 MMCR0 FC or DU (the guest runs in user mode).
    if (mmcr0 & 0xa0000000u) return;
    const uint32_t events[] = {(mmcr0 >> 6) & 127, mmcr0 & 63,
                               (mmcr1 >> 27) & 31, (mmcr1 >> 22) & 31};
    for (unsigned i = 0; i < 4; ++i) {
        if (events[i] != 1) continue; // OS_PM_MMCR{0,1}_PMCn_CPU_CYCLES
        auto reg = p + 0x308 + i * 4;
        st32(reg, ld32(reg) + uint32_t(now - before) * 20u);
    }
}
// The first reserved byte in Cpu is a per-thread fast path hint. It does
// not change the Cpu layout or the semantics of older translations. Only
// modules reading PMCs emit the conditional basic-block accounting calls.
static void arm_events(Cpu* c, uint32_t p) {
    c->pad_[0] = 0;
    if ((p & 7) || !cafe_sync::mapped(p, 0x320)) return;
    const auto a = ld32(p + 0x318), b = ld32(p + 0x31c);
    if (a & 0xa0000000u) return;
    const auto first = (a >> 6) & 127, second = a & 63, fourth = (b >> 22) & 31;
    for (auto event : {first, second, (b >> 27) & 31, fourth})
        if (event == 2 || event == 4) c->pad_[0] = 1;
    if (first == 5 || second == 10 || fourth == 11) c->pad_[0] = 1;
}
static void select(Cpu* c, uint32_t p) {
    if (p && !cafe_sync::mapped(p, 0x320)) return;
    monitor_update(address());
    current = {t_self, t_self ? t_self->run_id : 0, p};
    monitor_start(address());
    arm_events(c, address());
}
static bool active(const HostThread* t) {
    return t && t->initialized.load() && !t->service && !t->exited.load();
}
enum class Lap { Start, Stop, Read, Reset };
static void watch(Cpu* c, Lap op) {
    const auto p = arg(c, 0);
    if (!cafe_sync::mapped(p, 16)) { ret64(c, 0); return; }
    std::lock_guard<std::mutex> hold(cafe_watch::gate);
    const uint64_t start = ld64(p), now = timebase::guest_now(), total = ld64(p + 8);
    const uint64_t elapsed = start && now >= start ? now - start : 0;
    if (op == Lap::Start) st64(p, now);
    if (op == Lap::Stop || op == Lap::Reset) {
        st64(p, 0);
        st64(p + 8, op == Lap::Reset ? 0 : total + elapsed);
    }
    ret64(c, op == Lap::Start ? total : total + elapsed);
}
}
HLE(coreinit, OSSetExceptionCallbackEx) {
    cafe_context::exception(c, arg(c, 0), arg(c, 1), arg(c, 2));
}
HLE(coreinit, OSSetExceptionCallback) {
    cafe_context::exception(c, 1, arg(c, 0), arg(c, 1));
}
HLE(coreinit, OSStopWatchStart) { cafe_context::watch(c, cafe_context::Lap::Start); }
HLE(coreinit, OSStopWatchLap) { cafe_context::watch(c, cafe_context::Lap::Read); }
HLE(coreinit, OSStopWatchStop) { cafe_context::watch(c, cafe_context::Lap::Stop); }
HLE(coreinit, OSStopWatchReset) { cafe_context::watch(c, cafe_context::Lap::Reset); }
HLE(coreinit, OSGetCurrentContext) {
    ret(c, cafe_context::address());
}
HLE(coreinit, OSSetCurrentContext) { cafe_context::select(c, arg(c, 0)); }
HLE(coreinit, OSGetArgcArgv) {
    const auto argc = arg(c, 0), argv = arg(c, 1);
    if (!cafe_sync::mapped(argc, 4) || !cafe_sync::mapped(argv, 4)) return;
    std::lock_guard<std::mutex> hold(g_threads_mutex);
    for (const auto& pair : g_threads) {
        const auto* t = pair.second;
        if (!t || !t->is_main) continue;
        st32(argc, t->argc);
        st32(argv, t->argv);
        return;
    }
    st32(argc, 0);
    st32(argv, 0);
}
HLE(coreinit, OSClearStack) {
    if (!t_self || !t_self->stack_bounds_valid) return;
    const uint32_t low = t_self->stack_bottom, sp = c->r[1], value = arg(c, 0);
    if (sp > t_self->stack_top || sp <= low || (sp | low) & 3 ||
        !cafe_sync::mapped(low, sp - low)) return;
    // Keep the thread's bottom sentinel and all live stack frames.
    for (auto p = low + 4; p < sp; p += 4) st32(p, value);
}
HLE(coreinit, __OSSetCurrentUserContext) { cafe_context::select(c, arg(c, 0)); }
HLE(coreinit, OSInitContext) {
    const auto p = arg(c, 0);
    if (!cafe_sync::mapped(p, 0x320)) return;
    memset(mem::ptr(p), 0, 0x320);
    st64(p, cafe_context::tag);
    st32(p + 0x0c, arg(c, 2));
    st32(p + 0x10, c->r[2]);
    st32(p + 0x3c, c->r[13]);
    st32(p + 0x98, arg(c, 1));
    cafe_coroutine::remember(c, p, false);
}
HLE(coreinit, OSDumpContext) {
    const auto p = arg(c, 0);
    if (!cafe_sync::mapped(p, 0x320)) return;
    LOG("[context %08X] pc=%08X lr=%08X ctr=%08X sp=%08X cr=%08X", p, ld32(p + 0x98),
        ld32(p + 0x8c), ld32(p + 0x90), ld32(p + 0x0c), ld32(p + 0x88));
}
HLE(coreinit, OSSaveFPUContext) {
    const auto p = arg(c, 0);
    if (!cafe_sync::mapped(p, 0x320)) return;
    st32(p + 0xb4, c->fpscr);
    for (unsigned i = 0; i < 32; ++i) {
        stf64(p + 0xb8 + i * 8, c->f[i].ps0);
        stf64(p + 0x1e0 + i * 8, c->f[i].ps1);
    }
}
HLE(coreinit, OSLoadFPUContext) {
    const auto p = arg(c, 0);
    if (!cafe_sync::mapped(p, 0x320)) return;
    c->fpscr = ld32(p + 0xb4);
    for (unsigned i = 0; i < 32; ++i) {
        c->f[i].ps0 = ldf64(p + 0xb8 + i * 8);
        c->f[i].ps1 = ldf64(p + 0x1e0 + i * 8);
    }
}
// WUT coreinit/performancemonitor.h orders mask bits as MMCR0, MMCR1,
// PMC1..4. The guest OSContext stores PMC1..4 first. This writes only the
// selected guest registers and never accesses a host performance counter.
HLE(coreinit, OSSetPerformanceMonitor) {
    constexpr uint32_t offsets[] = {0x318, 0x31c, 0x308, 0x30c, 0x310, 0x314};
    const auto p = cafe_context::address(), mask = arg(c, 0);
    if ((p & 7) || !cafe_sync::mapped(p, 0x320)) return;
    cafe_context::monitor_update(p);
    for (unsigned i = 0; i < 6; ++i)
        if (mask & (1u << i)) st32(p + offsets[i], arg(c, i + 1));
    cafe_context::arm_events(c, p);
}
// WUT performancemonitor.h event selectors. The translator does not
// speculate, so instructions dispatched and retired follow the same path.
// No host, HLE or skipped branch instructions are counted.
extern "C" void nexo_monitor_block(uint32_t counts) {
    const auto p = cafe_context::address();
    if ((p & 7) || !cafe_sync::mapped(p, 0x320)) return;
    const auto a = ld32(p + 0x318), b = ld32(p + 0x31c);
    if (a & 0xa0000000u) return;
    const uint32_t events[] = {(a >> 6) & 127, a & 63, (b >> 27) & 31, (b >> 22) & 31};
    for (unsigned i = 0; i < 4; ++i) {
        const auto event = events[i];
        uint32_t n = 0;
        if (event == 2 || event == 4) n = counts & 255;
        else if (i == 0 && event == 5) n = (counts >> 16) & 255;  // eieio
        else if (i == 1 && event == 10) n = (counts >> 8) & 255;  // loads and stores
        else if (i == 3 && event == 11) n = counts >> 24;         // sync
        const auto reg = p + 0x308 + 4*i;
        if (n) st32(reg, ld32(reg) + n);
    }
}
// User mfspr encodings from Espresso SPR definitions. Only reads of these
// six user registers are emitted by the translated monitor pass.
extern "C" uint32_t nexo_read_monitor(uint32_t spr) {
    const auto p = cafe_context::address();
    if ((p & 7) || !cafe_sync::mapped(p, 0x320)) return 0;
    cafe_context::monitor_update(p);
    switch (spr) {
        case 0x3a8: return ld32(p + 0x318); // UMMCR0
        case 0x3a9: return ld32(p + 0x308); // UPMC1
        case 0x3aa: return ld32(p + 0x30c); // UPMC2
        case 0x3ac: return ld32(p + 0x31c); // UMMCR1
        case 0x3ad: return ld32(p + 0x310); // UPMC3
        case 0x3ae: return ld32(p + 0x314); // UPMC4
        default: return 0;
    }
}
// The PPCArch accessors operate on the guest OSContext. Sample the old
// configuration first, so a control write cannot reclassify past cycles.
namespace cafe_context {
static void write_monitor(Cpu* c, uint32_t offset) {
    const auto p = address();
    if ((p & 7) || !cafe_sync::mapped(p, 0x320)) return;
    monitor_update(p);
    st32(p + offset, arg(c, 0));
    if (offset >= 0x318) arm_events(c, p);
}
}
HLE(coreinit, PPCMfmmcr0) { ret(c, nexo_read_monitor(936)); }
HLE(coreinit, PPCMfmmcr1) { ret(c, nexo_read_monitor(940)); }
HLE(coreinit, PPCMfpmc1) { ret(c, nexo_read_monitor(937)); }
HLE(coreinit, PPCMfpmc2) { ret(c, nexo_read_monitor(938)); }
HLE(coreinit, PPCMfpmc3) { ret(c, nexo_read_monitor(941)); }
HLE(coreinit, PPCMfpmc4) { ret(c, nexo_read_monitor(942)); }
HLE(coreinit, PPCMtmmcr0) { cafe_context::write_monitor(c, 0x318); }
HLE(coreinit, PPCMtmmcr1) { cafe_context::write_monitor(c, 0x31c); }
HLE(coreinit, PPCMtpmc1) { cafe_context::write_monitor(c, 0x308); }
HLE(coreinit, PPCMtpmc2) { cafe_context::write_monitor(c, 0x30c); }
HLE(coreinit, PPCMtpmc3) { cafe_context::write_monitor(c, 0x310); }
HLE(coreinit, PPCMtpmc4) { cafe_context::write_monitor(c, 0x314); }

// Keep the same architectural state and memory ordering as the translated
// mffs, mtfsf, mtfsb0/1, isync, eieio and sync instructions in ppc2c.
HLE(coreinit, PPCMffpscr) { ret(c, c->fpscr); }
HLE(coreinit, PPCMtfpscr) { c->fpscr = arg(c, 0); }
HLE(coreinit, PPCSetFpIEEEMode) { c->fpscr &= ~4u; }
HLE(coreinit, PPCSetFpNonIEEEMode) { c->fpscr |= 4u; }
HLE(coreinit, PPCIsync) { std::atomic_thread_fence(std::memory_order_acquire); }
HLE(coreinit, PPCEieio) { std::atomic_thread_fence(std::memory_order_seq_cst); }
HLE(coreinit, PPCSync) { std::atomic_thread_fence(std::memory_order_seq_cst); }
// Capture the user register image described by WUT coreinit/context.h.
// Preserve the scheduler's fields (spinlocks, core time and affinity) when
// the destination is embedded in an OSThread. No host stack data is stored.
HLE(coreinit, OSSaveContext) {
    const auto p = arg(c, 0);
    if ((p & 7) || !cafe_sync::mapped(p, 0x320)) return ret(c, UINT32_MAX);
    cafe_coroutine::initial.erase(p);
    const auto current = cafe_context::address();
    cafe_context::monitor_update(current);
    if (current != p && cafe_sync::mapped(current, 0x320))
        std::memmove(mem::ptr(p + 0x308), mem::ptr(current + 0x308), 24);
    st64(p, cafe_context::tag);
    for (unsigned i = 0; i < 32; ++i) st32(p + 8 + i * 4, c->r[i]);
    st32(p + 0x88, ppc_mfcr(c));
    st32(p + 0x8c, c->lr);
    st32(p + 0x90, c->ctr);
    st32(p + 0x94, ppc_mfxer(c));
    st32(p + 0x98, c->lr); // Return PC at the imported call boundary.
    hle_impl_coreinit_OSSaveFPUContext(c);
    st16(p + 0x1ba, ld16(p + 0x1ba) | 0x10); // OS_CONTEXT_STATE_USERMODE_SAVED
    for (unsigned i = 0; i < 8; ++i) st32(p + 0x1bc + 4 * i, c->gqr[i]);
    st32(p + 0x1dc, threads::current_core());
    ret(c, 0);
}
#include "coreinit_resume.inc"
HLE(coreinit, OSCheckActiveThreads) {
    std::lock_guard<std::mutex> hold(g_threads_mutex);
    uint32_t n = 0;
    for (auto& pair : g_threads) n += cafe_context::active(pair.second);
    ret(c, n);
}
HLE(coreinit, OSGetActiveThreadLink) {
    const auto p = arg(c, 0), out = arg(c, 1);
    if (!cafe_sync::mapped(out, 8)) return;
    std::lock_guard<std::mutex> hold(g_threads_mutex);
    uint32_t prev = 0, next = 0;
    bool found = false;
    for (auto [addr, t] : g_threads) {
        if (!cafe_context::active(t)) continue;
        if (addr == p) found = true;
        if (addr < p && addr > prev) prev = addr;
        if (addr > p && (!next || addr < next)) next = addr;
    }
    st32(out, found ? next : 0);
    st32(out + 4, found ? prev : 0);
}
