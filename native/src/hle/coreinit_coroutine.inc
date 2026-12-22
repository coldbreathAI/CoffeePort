// Cafe OSCoroutine is a 0x180-byte guest register image. Translated calls
// also have live C++ frames. Keep those on a separate stack on the calling
// thread, so a yield never re-enters the guest function at its beginning.
// No native addresses or host jump buffers are ever read from guest memory.
#include <exception>
#include <new>
#if defined(__SWITCH__)
#include <malloc.h>
extern "C" {
#include <switch/kernel/virtmem.h>
#include <switch/kernel/svc.h>
}
#elif defined(_WIN32)
#include <windows.h>
#else
#include <ucontext.h>
#endif

extern "C" void** nexo_context_slot();
extern "C" uint64_t nexo_context_scope();

namespace cafe_coroutine {
constexpr uint32_t size = 0x180;
constexpr size_t stack_bytes = 2u << 20;
constexpr unsigned max_stacks = 64;
static std::atomic<unsigned> stack_count{0};

static bool valid_stack(uint32_t sp) {
    return !(sp & 7) && sp >= 0x40 && cafe_sync::mapped(sp - 0x40, 0x40);
}

static void save(Cpu* c, uint32_t p) {
    st32(p, c->lr);
    st32(p + 4, ppc_mfcr(c));
    st32(p + 8, c->gqr[1]);
    st32(p + 12, c->r[1]);
    st32(p + 16, c->r[2]);
    st32(p + 20, c->r[13]);
    for (unsigned i = 0; i < 18; ++i) {
        st32(p + 0x18 + 4 * i, c->r[14 + i]);
        stf64(p + 0x60 + 8 * i, c->f[14 + i].ps0);
        stf32(p + 0xf0 + 8 * i, float(c->f[14 + i].ps0));
        stf32(p + 0xf4 + 8 * i, float(c->f[14 + i].ps1));
    }
}

static void load(Cpu* c, uint32_t p) {
    c->lr = ld32(p);
    c->pc = c->lr;
    ppc_mtcrf(c, 0xff, ld32(p + 4));
    c->gqr[1] = ld32(p + 8);
    c->r[1] = ld32(p + 12);
    c->r[2] = ld32(p + 16);
    c->r[3] = 1;
    c->r[13] = ld32(p + 20);
    for (unsigned i = 0; i < 18; ++i) {
        c->r[14 + i] = ld32(p + 0x18 + 4 * i);
        c->f[14 + i].ps0 = ldf64(p + 0x60 + 8 * i);
        c->f[14 + i].ps1 = ldf32(p + 0xf4 + 8 * i);
    }
    c->res_addr = 0xffffffffu;
}

[[noreturn]] static void enter();

#if defined(__SWITCH__)
// AAPCS64 nonvolatile registers and FP state, including x28 in builds
// that reserve it for the guest memory base. The first RET starts enter().
struct alignas(16) Registers {
    uint64_t x19_to_x30[12], d8_to_d15[8], sp, fpcr, fpsr;
};
static_assert(offsetof(Registers, sp) == 160 && offsetof(Registers, fpsr) == 176);
extern "C" void coffee_swap_stack(Registers* from, const Registers* to);
asm(R"(
.pushsection .text.coffee_swap_stack,"ax",%progbits
.balign 4
.type coffee_swap_stack,%function
coffee_swap_stack:
    stp x19,x20,[x0,#0]
    stp x21,x22,[x0,#16]
    stp x23,x24,[x0,#32]
    stp x25,x26,[x0,#48]
    stp x27,x28,[x0,#64]
    stp x29,x30,[x0,#80]
    stp d8,d9,[x0,#96]
    stp d10,d11,[x0,#112]
    stp d12,d13,[x0,#128]
    stp d14,d15,[x0,#144]
    mov x9,sp
    mrs x10,fpcr
    mrs x11,fpsr
    stp x9,x10,[x0,#160]
    str x11,[x0,#176]
    ldp x19,x20,[x1,#0]
    ldp x21,x22,[x1,#16]
    ldp x23,x24,[x1,#32]
    ldp x25,x26,[x1,#48]
    ldp x27,x28,[x1,#64]
    ldp x29,x30,[x1,#80]
    ldp d8,d9,[x1,#96]
    ldp d10,d11,[x1,#112]
    ldp d12,d13,[x1,#128]
    ldp d14,d15,[x1,#144]
    ldp x9,x10,[x1,#160]
    ldr x11,[x1,#176]
    mov sp,x9
    msr fpcr,x10
    msr fpsr,x11
    ret
.size coffee_swap_stack,.-coffee_swap_stack
.popsection
)");
struct Stack {
    Registers regs{};
    void* backing = nullptr;
    void* mapped = nullptr;
    bool create(Stack&) {
        backing = memalign(4096, stack_bytes);
        if (!backing) return false;
        virtmemLock();
        mapped = virtmemFindStack(stack_bytes, 0x10000);
        if (mapped && svcMapMemory(mapped, backing, stack_bytes)) mapped = nullptr;
        virtmemUnlock();
        if (!mapped) return false;
        regs.sp = uintptr_t(mapped) + stack_bytes;
        regs.x19_to_x30[11] = uintptr_t(&enter);
        asm volatile("mov %0, x28" : "=r"(regs.x19_to_x30[9]));
        asm volatile("mrs %0, fpcr" : "=r"(regs.fpcr));
        return true;
    }
    void resume(Stack& next) { coffee_swap_stack(&regs, &next.regs); }
    ~Stack() {
        if (mapped && svcUnmapMemory(mapped, backing, stack_bytes))
            fatal("Could not release a coroutine stack");
        free(backing);
    }
};
#elif defined(_WIN32)
struct Stack {
    void* handle = nullptr;
    bool root = false, converted = false;
    static VOID WINAPI entry(void*) { enter(); }
    bool create(Stack& main) {
        if (!main.handle) {
            main.root = true;
            main.converted = !IsThreadAFiber();
            main.handle = main.converted ? ConvertThreadToFiberEx(nullptr, FIBER_FLAG_FLOAT_SWITCH)
                                         : GetCurrentFiber();
            if (!main.handle) return false;
        }
        handle = CreateFiberEx(0, stack_bytes, FIBER_FLAG_FLOAT_SWITCH, entry, nullptr);
        return handle != nullptr;
    }
    void resume(Stack& next) { SwitchToFiber(next.handle); }
    ~Stack() {
        if (handle && !root) DeleteFiber(handle);
        if (handle && converted) ConvertFiberToThread();
    }
};
#else
struct Stack {
    ucontext_t regs{};
    uint8_t* storage = nullptr;
    bool create(Stack&) {
        if (getcontext(&regs)) return false;
        storage = new (std::nothrow) uint8_t[stack_bytes];
        if (!storage) return false;
        regs.uc_stack = { };
        regs.uc_stack.ss_sp = storage;
        regs.uc_stack.ss_size = stack_bytes;
        regs.uc_link = nullptr;
        makecontext(&regs, enter, 0);
        return true;
    }
    void resume(Stack& next) {
        if (swapcontext(&regs, &next.regs)) fatal("Could not switch coroutine stacks");
    }
    ~Stack() { delete[] storage; }
};
#endif

struct Frame {
    Stack stack;
    Frame* next = nullptr;
    void* jumps = nullptr;
    // A translated OSLoad caller can be paused on a different native stack.
    // Only its own generated C frame may jump to the selected continuation.
    void* destination = nullptr;
    bool waiting_load = false;
    uint64_t scope = 0;
    uint32_t origin = 0;
    uint32_t address = 0, lr = 0;
};
struct Session {
    Frame root;
    Frame* active = &root;
    Frame* caller = nullptr;
    Frame* finished = nullptr;
    Cpu* cpu;
    std::exception_ptr failure;
    explicit Session(Cpu* c) : cpu(c) {}

    Frame* suspended(uint32_t address) {
        for (auto* f = &root; f; f = f->next)
            if (f != active && !f->waiting_load && f->address == address) return f;
        return nullptr;
    }
    Frame* create() {
        if (stack_count.fetch_add(1) >= max_stacks) {
            --stack_count;
            return nullptr;
        }
        auto* f = new (std::nothrow) Frame;
        if (!f || !f->stack.create(root.stack)) {
            delete f;
            --stack_count;
            return nullptr;
        }
        f->next = root.next;
        root.next = f;
        return f;
    }
    void discard(Frame* f) {
        if (f == &root || f == active) return;
        for (auto* prev = &root; prev->next; prev = prev->next) {
            if (prev->next != f) continue;
            prev->next = f->next;
            if (caller == f) caller = &root;
            delete f;
            --stack_count;
            return;
        }
    }
    ~Session() { while (root.next) discard(root.next); }

    void swap(Frame* target) {
        auto* before = active;
        before->jumps = *nexo_context_slot();
        *nexo_context_slot() = target->jumps;
        caller = before;
        active = target;
        before->stack.resume(target->stack);
        // Returning here means another switch resumed this exact call.
        if (finished) {
            discard(finished);
            finished = nullptr;
        }
        if (failure) std::rethrow_exception(failure);
    }
    void transfer(Frame* target, uint32_t image) {
        load(cpu, image);
        swap(target);
    }
};
static thread_local Session* session = nullptr;

// Never dispatch a stale saved PC as a new entry. Only recent OSInit records
// created by this CPU may start a fresh stack via the standalone load APIs.
struct Initial {
    Cpu* owner;
    uint32_t entry, stack;
    bool coroutine;
};
static thread_local std::map<uint32_t, Initial> initial;
static void remember(Cpu* c, uint32_t image, bool coroutine) {
    if (session && session->cpu == c) {
        // Reinitializing a parked standalone coroutine retires its old stack.
        for (auto* f = session->root.next; f; f = f->next) {
            if (f != session->active && f->waiting_load && f->origin == image &&
                f->scope == nexo_context_scope()) {
                session->discard(f);
                break;
            }
        }
    }
    initial.erase(image);
    if (initial.size() < max_stacks)
        initial.emplace(image, Initial{c, arg(c, 1), arg(c, 2), coroutine});
}
static void reset() {
    delete session;
    session = nullptr;
    initial.clear();
}

[[noreturn]] static void enter() {
    Session& s = *session;
    try {
        s.cpu->lr = 0;
        ppc_dispatch(s.cpu);
        if (s.caller->waiting_load)
            fatal("Loaded guest entry returned without a continuation");
    } catch (...) {
        // Never unwind an exception across disjoint native stacks.
        s.failure = std::current_exception();
    }
    s.finished = s.active;
    Frame* target = s.failure ? &s.root : s.caller;
    if (target->waiting_load) s.swap(target);
    else s.transfer(target, target->address);
    fatal("A finished coroutine was resumed");
}

static void fiber(Cpu* c, unsigned index) {
    const uint32_t entry = arg(c, index), stack = arg(c, index + 1);
    if (!valid_stack(stack) || !entry || (entry & 3) || !dispatch::lookup(entry)) {
        ret(c, uint32_t(-1));
        return;
    }
    struct Restore {
        Cpu* c;
        uint32_t sp;
        ~Restore() { c->r[1] = sp; }
    } restore{c, c->r[1]};
    c->r[1] = stack;
    if (index) ret(c, guest_call(c, entry, {arg(c, 0), arg(c, 1), arg(c, 2), arg(c, 3)}));
    else ret(c, guest_call(c, entry));
}
} // namespace cafe_coroutine

HLE(coreinit, OSInitCoroutine) {
    using namespace cafe_coroutine;
    const uint32_t p = arg(c, 0), entry = arg(c, 1), stack = arg(c, 2);
    if (!cafe_sync::mapped(p, size)) return;
    if (session) {
        if (Frame* old = session->suspended(p)) {
            if (old == &session->root) return;
            session->discard(old);
        }
    }
    std::memset(mem::ptr(p), 0, size);
    st32(p, entry);
    st32(p + 8, c->gqr[1]);
    st32(p + 12, stack);
    st32(p + 16, c->r[2]);
    st32(p + 20, c->r[13]);
    remember(c, p, true);
}

// The translated caller owns the live continuation. The guest owns only
// the portable register image, never the native stack or return addresses.
HLE(coreinit, OSSaveCoroutine) {
    using namespace cafe_coroutine;
    const auto p = arg(c, 0);
    if ((p & 7) || !cafe_sync::mapped(p, size) ||
        (session && (session->cpu != c || session->suspended(p)))) return ret(c, UINT32_MAX);
    initial.erase(p);
    save(c, p);
    ret(c, 0);
}
HLE(coreinit, OSSwitchCoroutine) {
    using namespace cafe_coroutine;
    const uint32_t from = arg(c, 0), to = arg(c, 1);
    if (!cafe_sync::mapped(from, size) || !cafe_sync::mapped(to, size) ||
        (from < to ? to - from : from - to) < size || !valid_stack(ld32(to + 12))) return;
    if (!session) session = new (std::nothrow) Session(c);
    if (!session) fatal("Could not allocate coroutine state");
    Session& s = *session;
    if (s.cpu != c || s.suspended(from)) {
        LOG("[coreinit] conflicting coroutine owner");
        return;
    }
    Frame* target = s.suspended(to);
    const uint32_t entry = ld32(to);
    if (target) {
        if (target->lr != entry) {
            LOG("[coreinit] stale coroutine return address");
            return;
        }
    } else {
        if (!entry || (entry & 3) || !dispatch::lookup(entry)) {
            LOG("[coreinit] invalid coroutine entry %08X", entry);
            return;
        }
        target = s.create();
        if (!target) fatal("Could not allocate coroutine stack");
    }
    s.active->address = from;
    s.active->lr = c->lr;
    initial.erase(from);
    initial.erase(to);
    save(c, from);
    s.transfer(target, to);
}
HLE(coreinit, OSSwitchFiber) { cafe_coroutine::fiber(c, 0); }
HLE(coreinit, OSSwitchFiberEx) { cafe_coroutine::fiber(c, 4); }
