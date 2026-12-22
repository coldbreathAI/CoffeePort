// SPDX-License-Identifier: MPL-2.0
// The host has a single foreground title. Keep all cores on the same status.
#include <algorithm>
#include <mutex>
#include <vector>
#include "coreinit_generic_range.inc"
#ifdef __SWITCH__
namespace hostui { bool closing_requested(); }
namespace usb_session { void poll_keys(Cpu*); }
#endif
namespace cafe_proc {
struct Callback { uint32_t type, fn, param, priority, core; };
static std::mutex guard;
static std::vector<Callback> callbacks;
static uint32_t saveFn, saveArg;
static bool extended, initialized, closing;
static unsigned dispatched;
struct Background { uint32_t fn, param; uint64_t ticks; };
static std::vector<Background> background;
static uint32_t pool, pool_bytes, stack_size=0x2000;
// Budget for the three guest cores and the message receiver. Callback
// accounting follows the 5.5.5 observations in Cemu's proc_ui.cpp.
static uint32_t required(uint32_t count) {
    auto total=uint64_t(stack_size)*4 + uint64_t(count)*0x8c0 + 100;
    return total>UINT32_MAX ? 0u : uint32_t(total);
}
static bool room() {
    // Metadata remains host-side. Do not retain guest pointers to
    // individual allocation slots after the callback list is cleared.
    if (!pool) return true;
    auto bytes=required(uint32_t(cafe_proc::callbacks.size()+background.size()+1));
    return bytes && bytes<=pool_bytes;
}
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
    if (initialized && !closing && room()) callbacks.push_back(item);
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
HLE(proc_ui, ProcUICalcMemorySize) {
    std::lock_guard hold(cafe_proc::guard);
    ret(c,cafe_proc::required(arg(c,0)));
}
HLE(proc_ui, ProcUISetMemoryPool) {
    using namespace cafe_proc;
    std::lock_guard hold(guard);
    const auto p=arg(c,0), size=arg(c,1);
    auto minimum=required(uint32_t(cafe_proc::callbacks.size()+background.size()));
    if ((p&3) || p<mem::kMem2Start || !minimum || size<minimum || !cafe_sync::mapped(p,size)) {
        ret(c,uint32_t(-1)); return;
    }
    pool=p; pool_bytes=size; ret(c,0);
}
HLE(proc_ui, ProcUISetCallbackStackSize) {
    using namespace cafe_proc;
    std::lock_guard hold(guard);
    auto old=stack_size;
    stack_size=arg(c,0);
    auto bytes=required(uint32_t(cafe_proc::callbacks.size()+background.size()));
    if (!stack_size || !bytes || (pool && bytes>pool_bytes)) stack_size=old;
}
HLE(proc_ui, ProcUIRegisterBackgroundCallback) {
    using namespace cafe_proc;
    std::lock_guard hold(guard);
    // A foreground-only runtime never dispatches these on a normal frame.
    if (initialized && !closing && arg(c,0) && !(arg(c,0)&3) && room())
        background.push_back({arg(c,0),arg(c,1),arg64(c,5)});
}
HLE(proc_ui, ProcUIInit) { cafe_proc::init(c, false); }
HLE(proc_ui, ProcUIInitEx) { cafe_proc::init(c, true); }
HLE(proc_ui, ProcUIRegisterCallback) { cafe_proc::add(c, false); }
HLE(proc_ui, ProcUIRegisterCallbackCore) { cafe_proc::add(c, true); }
HLE(proc_ui, ProcUIProcessMessages) {
    const bool exiting=cafe_proc::exit_requested();
#ifdef __SWITCH__
    if(!exiting)usb_session::poll_keys(c);
#endif
    cafe_proc::messages(c,exiting);
}
HLE(proc_ui, ProcUISubProcessMessages) { cafe_proc::messages(c, cafe_proc::exit_requested()); }
HLE(proc_ui, ProcUIInForeground) {
    std::lock_guard<std::mutex> hold(cafe_proc::guard);
    ret(c, cafe_proc::initialized && !cafe_proc::closing);
}
HLE(proc_ui, ProcUIIsRunning) {
    std::lock_guard<std::mutex> hold(cafe_proc::guard);
    ret(c, cafe_proc::initialized);
}
HLE(proc_ui, ProcUIInShutdown) {
    std::lock_guard<std::mutex> hold(cafe_proc::guard);
    ret(c, cafe_proc::closing || cafe_proc::exit_requested());
}
HLE(proc_ui, ProcUISetSaveCallback) {
    std::lock_guard<std::mutex> hold(cafe_proc::guard);
    if (cafe_proc::initialized && !cafe_proc::closing) {
        cafe_proc::saveFn=arg(c,0);
        cafe_proc::saveArg=arg(c,1);
        cafe_proc::extended=true;
    }
}
HLE(proc_ui, ProcUIClearCallbacks) {
    std::lock_guard<std::mutex> hold(cafe_proc::guard);
    cafe_proc::callbacks.clear();
    cafe_proc::background.clear();
}
HLE(proc_ui, ProcUIDrawDoneRelease) {
    // There is no separate guest background application to give the display to.
    std::atomic_thread_fence(std::memory_order_release);
}
HLE(proc_ui, ProcUIShutdown) {
    std::lock_guard<std::mutex> hold(cafe_proc::guard);
    cafe_proc::callbacks.clear();
    cafe_proc::background.clear();
    cafe_proc::saveFn = 0;
    cafe_proc::initialized = false;
    cafe_proc::pool = cafe_proc::pool_bytes = 0;
    cafe_proc::stack_size = 0x2000;
    cafe_proc::closing = true;
}
