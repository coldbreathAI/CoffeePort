// Thread deallocation occurs on a different guest stack. The callback
// may release both the old OSThread and its stack, so never read either
// after calling it. Reusing an address invalidates any queued old job.
namespace cafe_deallocation {
static void deliver(Cpu* service, const Task& task) {
    auto* t = host_thread(task.thread);
    if (!t || t != task.target) return;
    {
        std::lock_guard<std::mutex> hold(t->m);
        if (!t->deallocating || !t->exited.load() || t->run_id != task.run) return;
    }
    const auto sp = service->r[1];
    try {
        guest_call(service, task.fn, {task.thread, task.stack});
    } catch (const GuestExit&) {
        service->r[1] = sp;
    }
    std::lock_guard<std::mutex> hold(t->m);
    // The guest may have freed both structures. OSRunThread and a delayed
    // cleanup registration must not resurrect this handle after delivery.
    t->initialized = false;
    t->deallocating = false;
}
static void worker() {
    auto* cpu = threads::make_service_cpu("thread deallocator", 0x10000);
    host::set_thread_name("thread deallocator");
    for (;;) {
        Task job;
        {
            std::unique_lock<std::mutex> hold(gate);
            changed.wait(hold, [] { return !jobs.empty(); });
            job = jobs.front();
            jobs.pop_front();
        }
        threads::service_begin();
        threads::set_service_core(job.core);
        const bool took = threads::ensure_core();
        deliver(cpu, job);
        cafe_scheduler::release(t_self);
        if (took) threads::release_core();
        threads::service_end();
    }
}
static void start() {
    static std::once_flag once;
    std::call_once(once, [] { host::start_thread(worker, 2 << 20); });
}
}
HLE(coreinit, OSSetThreadDeallocator) {
    const auto p = arg(c, 0), fn = arg(c, 1);
    auto* t = host_thread(p);
    if (!t || t->service || !cafe_sync::mapped(p, 0x6a0)) { ret(c, 0); return; }
    std::lock_guard<std::mutex> hold(t->m);
    if (t->deallocating || t->joined || (t->detached && t->exited.load())) {
        ret(c, 0);
        return;
    }
    ret(c, t->deallocator);
    if (fn && ((fn & 3) || !dispatch::lookup(fn))) return;
    if (fn) cafe_deallocation::start();
    t->deallocator = fn;
    st32(p + 0x5d0, fn);
}
