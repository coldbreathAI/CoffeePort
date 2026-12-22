// SPDX-License-Identifier: MPL-2.0
// OSContext and OSCoroutine are guest register images. The matching live C
// continuation stays in the generated caller (core/jump_context.py). No guest
// address is interpreted as a native PC, frame pointer or jump buffer.
extern "C" const unsigned nexo_code_end;
namespace cafe_resume {
using Find = void* (*)(void*, Cpu*, uint32_t, uint32_t, uint32_t, uint32_t);
struct Request {
    Cpu* cpu;
    Find find;
    void* target = nullptr;
};
static thread_local Request* pending;

static void restore_context(Cpu* c, uint32_t p, bool select) {
    if (select) cafe_context::select(c, p);
    const auto current = cafe_context::address();
    if (current != p && cafe_sync::mapped(current, 0x320))
        std::memmove(mem::ptr(current + 0x308), mem::ptr(p + 0x308), 24);
    cafe_context::monitor_start(current);
    cafe_context::arm_events(c, current);
    hle_impl_coreinit_OSLoadFPUContext(c);
    for (unsigned i = 0; i < 32; ++i) c->r[i] = ld32(p + 8 + i * 4);
    ppc_mtcrf(c, 0xff, ld32(p + 0x88));
    c->lr = ld32(p + 0x8c);
    c->ctr = ld32(p + 0x90);
    ppc_mtxer(c, ld32(p + 0x94));
    c->pc = ld32(p + 0x98);
    for (unsigned i = 0; i < 8; ++i) c->gqr[i] = ld32(p + 0x1bc + 4 * i);
    c->res_addr = UINT32_MAX;
}

static void resume(Cpu* c, bool coroutine, bool select) {
    using namespace cafe_coroutine;
    auto* request = pending;
    pending = nullptr; // Consumed before dispatch or any native stack switch.
    if (!request || request->cpu != c || !request->find)
        fatal("Context load requires a translated continuation");
    const uint32_t p = arg(c, 0), result = arg(c, 1);
    if ((p & 7) || !cafe_sync::mapped(p, coroutine ? size : 0x320) ||
        (!coroutine && ld64(p) != cafe_context::tag) || (session && session->cpu != c))
        return;
    const uint32_t pc = ld32(p + (coroutine ? 0 : 0x98)), sp = ld32(p + 12);
    if (!pc || (pc & 3) || !valid_stack(sp)) return;
    const auto init = initial.find(p);
    const bool fresh = init != initial.end();
    Frame* next = nullptr;
    void* mark = nullptr;
    if (fresh) {
        const auto& seed = init->second;
        if (pc < 0x02000000 || pc >= nexo_code_end ||
            seed.owner != c || seed.entry != pc || seed.stack != sp ||
            seed.coroutine != coroutine || !dispatch::lookup(pc) ||
            (!coroutine && (ld16(p + 0x1ba) & 0x10))) return;
        if (!session) session = new (std::nothrow) Session(c);
        if (!session || !(next = session->create())) return;
        next->origin = p;
        initial.erase(init);
    } else {
        if (!coroutine && (!(ld16(p + 0x1ba) & 0x10) || ld32(p + 0x8c) != pc)) return;
        auto match = [&](void* head) {
            return request->find(head, c, coroutine ? 2 : 1, p, sp, pc);
        };
        mark = match(*nexo_context_slot());
        if (!mark && session) {
            for (auto* f = &session->root; f; f = f->next) {
                if (f == session->active || !f->waiting_load ||
                    f->scope != nexo_context_scope()) continue;
                if ((mark = match(f->jumps))) { next = f; break; }
            }
        }
        if (!mark) return;
    }
    if (coroutine) {
        load(c, p);
        ret(c, result);
    } else restore_context(c, p, select);
    if (!next) {
        request->target = mark;
        return;
    }
    auto* before = session->active;
    before->scope = nexo_context_scope();
    before->waiting_load = true;
    next->destination = mark;
    session->swap(next);
    before->waiting_load = false;
    request->target = before->destination;
    before->destination = nullptr;
}
} // namespace cafe_resume

HLE(coreinit, OSLoadCoroutine) { cafe_resume::resume(c, true, false); }
HLE(coreinit, OSLoadContext) { cafe_resume::resume(c, false, false); }
HLE(coreinit, __OSSetAndLoadContext) { cafe_resume::resume(c, false, true); }

// Indirect branches may use a relocated import slot or the guest address
// returned by the module loader. Compare only resolved, registered functions.
extern "C" void imp_coreinit_OSSaveContext(Cpu*);
extern "C" void imp_coreinit_OSSaveCoroutine(Cpu*);
extern "C" void imp_coreinit_OSLoadContext(Cpu*);
extern "C" void imp_coreinit_OSLoadCoroutine(Cpu*);
extern "C" void imp_coreinit___OSSetAndLoadContext(Cpu*);
extern "C" uint32_t nexo_context_indirect(uint32_t pc, PpcFunc* service) {
    if (!service || pc < 0xc0000000 || (pc & 3)) return 0;
    const auto fn = dispatch::lookup(pc);
    uint32_t kind;
    if (fn == imp_coreinit_OSSaveContext) kind = 1;
    else if (fn == imp_coreinit_OSSaveCoroutine) kind = 2;
    else if (fn == imp_coreinit_OSLoadContext || fn == imp_coreinit_OSLoadCoroutine ||
             fn == imp_coreinit___OSSetAndLoadContext) kind = 3;
    else return 0;
    *service = fn;
    return kind;
}

// Both function pointers are compiled constants from the translator.
// Return to generated C before longjmp so all C++ HLE guards have unwound.
extern "C" void* nexo_context_request(Cpu* c, PpcFunc fn, cafe_resume::Find find) {
    cafe_resume::Request call{c, find};
    struct Clear {
        ~Clear() { cafe_resume::pending = nullptr; }
    } clear;
    cafe_resume::pending = &call;
    fn(c);
    return call.target;
}
