// SPDX-License-Identifier: MPL-2.0
// The host has a single foreground title. Keep all cores on the same status.
#include <algorithm>
#include <mutex>
#include <vector>
#ifdef __SWITCH__
namespace hostui { bool closing_requested(); }
#endif
namespace cafe_proc {
struct Callback { uint32_t type, fn, param, priority, core; };
static std::mutex guard;
static std::vector<Callback> callbacks;
static uint32_t saveFn, saveArg;
static bool extended, initialized, closing;
static unsigned dispatched;
static void init(Cpu* c, bool ex) {
    std::lock_guard<std::mutex> hold(guard);
    if (!initialized) {
        callbacks.clear();
        closing = false;
        dispatched = 0;
        initialized = true;
    }
    saveFn = arg(c, 0);
    saveArg = ex ? arg(c, 1) : 0;
    extended = ex;
}
static void add(Cpu* c, bool specific) {
    const uint32_t core = specific ? arg(c, 4) : 1;
    Callback item{arg(c, 0), arg(c, 1), arg(c, 2), arg(c, 3), core};
    if (item.type > 5 || !item.fn || core > 2) return;
    std::lock_guard<std::mutex> hold(guard);
    if (initialized && !closing) callbacks.push_back(item);
}
static void messages(Cpu* c, bool quit) {
    const unsigned core = unsigned(threads::current_core());
    const unsigned current = core < 3 ? core : 1;
    std::vector<Callback> pending;
    uint32_t fn = 0, param = 0;
    bool ex = false;
    {
        std::lock_guard<std::mutex> hold(guard);
        closing |= quit;
        if (!closing) { ret(c, 0); return; }
        if (!(dispatched & (1u << current))) {
            dispatched |= 1u << current;
            if (current == 1) { fn = saveFn; param = saveArg; ex = extended; }
            for (auto item : callbacks)
                if (item.type == 2 && item.core == current) pending.push_back(item);
        }
    }
    // Guest callbacks may call back into ProcUI. Never hold the list lock here.
    if (fn) {
        if (ex) guest_call(c, fn, {param});
        else guest_call(c, fn);
    }
    std::stable_sort(pending.begin(), pending.end(), [](auto a, auto b) {
        return a.priority > b.priority;
    });
    for (auto item : pending) guest_call(c, item.fn, {item.param});
    ret(c, 3);
}
static bool exit_requested() {
#ifdef __SWITCH__
    return hostui::closing_requested();
#else
    return false;
#endif
}
}
HLE(proc_ui, ProcUIInit) { cafe_proc::init(c, false); }
HLE(proc_ui, ProcUIInitEx) { cafe_proc::init(c, true); }
HLE(proc_ui, ProcUIRegisterCallback) { cafe_proc::add(c, false); }
HLE(proc_ui, ProcUIRegisterCallbackCore) { cafe_proc::add(c, true); }
HLE(proc_ui, ProcUIProcessMessages) { cafe_proc::messages(c, cafe_proc::exit_requested()); }
HLE(proc_ui, ProcUISubProcessMessages) { cafe_proc::messages(c, cafe_proc::exit_requested()); }
HLE(proc_ui, ProcUIInForeground) {
    std::lock_guard<std::mutex> hold(cafe_proc::guard);
    ret(c, cafe_proc::initialized && !cafe_proc::closing);
}
HLE(proc_ui, ProcUIIsRunning) {
    std::lock_guard<std::mutex> hold(cafe_proc::guard);
    ret(c, cafe_proc::initialized);
}
HLE(proc_ui, ProcUIClearCallbacks) {
    std::lock_guard<std::mutex> hold(cafe_proc::guard);
    cafe_proc::callbacks.clear();
}
HLE(proc_ui, ProcUIDrawDoneRelease) {
    // There is no separate guest background application to give the display to.
    std::atomic_thread_fence(std::memory_order_release);
}
HLE(proc_ui, ProcUIShutdown) {
    std::lock_guard<std::mutex> hold(cafe_proc::guard);
    cafe_proc::callbacks.clear();
    cafe_proc::saveFn = 0;
    cafe_proc::initialized = false;
    cafe_proc::closing = true;
}
