// WUT coreinit/{interrupts,kernel}.h. These are virtual, per-core bindings.
// No host interrupt vector, privileged register or executable pointer is
// exposed. Delivery requires an explicit source and a guest OSContext.
namespace cafe_interrupt {
struct Line { uint32_t handler; bool enabled, pending; };
struct Chain { uint32_t callback, stack, context; };
struct Controller {
    std::mutex gate;
    Line lines[13]{};
    Chain handlers[15]{};
};
static Controller controllers[3];
static Controller* current() {
    return t_self && t_self->core < 3 ? controllers + t_self->core : nullptr;
}
static bool callable(uint32_t p) {
    return p && !(p & 3) && dispatch::lookup(p);
}
static void mask(uint32_t type, bool enabled) {
    auto* ctl = current();
    if (!ctl || type >= 13) return;
    std::lock_guard<std::mutex> hold(ctl->gate);
    auto& line = ctl->lines[type];
    if (enabled) line.pending = false;
    line.enabled = enabled;
}
// Invoke only from a device service running on the target guest core.
// The service owns the callback CPU, separate from the interrupted thread.
bool deliver(Cpu* service, uint32_t type, uint32_t interrupted) {
    auto* ctl = current();
    if (!ctl || !service || type >= 13 || !cafe_sync::mapped(interrupted, 0x320)) return false;
    uint32_t handler;
    Chain external;
    {
        std::lock_guard<std::mutex> hold(ctl->gate);
        auto& line = ctl->lines[type];
        line.pending = true;
        if (!line.enabled || t_self->irq_off) return false;
        handler = line.handler;
        external = ctl->handlers[4]; // OS_EXCEPTION_TYPE_EXTERNAL_INTERRUPT
        if (!external.callback && !handler) return false;
        line.pending = false;
    }
    const uint32_t stack = external.callback && external.stack ? external.stack : service->r[1];
    if (!cafe_coroutine::valid_stack(stack)) return false;
    struct Restore {
        Cpu* cpu;
        uint32_t sp;
        ~Restore() { cpu->r[1] = sp; }
    } restore{service, service->r[1]};
    service->r[1] = stack;
    if (external.callback) guest_call(service, external.callback, {4, interrupted, external.context});
    else guest_call(service, handler, {type, interrupted});
    return true;
}
}
HLE(coreinit, __OSSetInterruptHandler) {
    const auto type = arg(c, 0), fn = arg(c, 1);
    auto* ctl = cafe_interrupt::current();
    if (!ctl || type >= 13 || (fn && !cafe_interrupt::callable(fn))) { ret(c, 0); return; }
    std::lock_guard<std::mutex> hold(ctl->gate);
    ret(c, ctl->lines[type].handler);
    ctl->lines[type].handler = fn;
}
HLE(coreinit, __OSDisableInterrupt) { cafe_interrupt::mask(arg(c, 0), false); }
HLE(coreinit, __OSClearAndEnableInterrupt) { cafe_interrupt::mask(arg(c, 0), true); }
HLE(coreinit, __KernelSetUserModeExHandler) {
    const auto type = arg(c, 0), src = arg(c, 1), prev = arg(c, 2);
    auto* ctl = cafe_interrupt::current();
    if (!ctl || type >= 15 || (src && !cafe_sync::mapped(src, 12)) ||
        (prev && !cafe_sync::mapped(prev, 12))) return;
    cafe_interrupt::Chain next{};
    if (src) {
        next = {ld32(src), ld32(src + 4), ld32(src + 8)};
        if ((next.callback && !cafe_interrupt::callable(next.callback)) ||
            (next.stack && !cafe_coroutine::valid_stack(next.stack)) ||
            (next.context && !cafe_sync::mapped(next.context, 0x320))) return;
    }
    std::lock_guard<std::mutex> hold(ctl->gate);
    const auto old = ctl->handlers[type];
    ctl->handlers[type] = next;
    if (prev) {
        st32(prev, old.callback);
        st32(prev + 4, old.stack);
        st32(prev + 8, old.context);
    }
}
