// Only service threads use this boundary. Synchronous guest calls must
// propagate OSExitThread to the calling guest's own thread_main instead.
#pragma once
#include <initializer_list>

namespace cafe_service {
inline bool invoke(Cpu* c, uint32_t fn, std::initializer_list<uint32_t> args) {
    const auto sp = c->r[1], r2 = c->r[2], r13 = c->r[13];
    const auto lr = c->lr, ctr = c->ctr, pc = c->pc;
    try {
        guest_call(c, fn, args);
        return true;
    } catch (const GuestExit&) {
        // A nonlocal exit bypasses guest_call's epilogue. Never let a guest
        // terminate the detached host worker or reuse its abandoned stack.
        c->r[1] = sp;
        c->r[2] = r2;
        c->r[13] = r13;
        c->lr = lr;
        c->ctr = ctr;
        c->pc = pc;
        return false;
    }
}
}
