"""Keep live host continuations for Green Hills jumps and Cafe user contexts."""

import json
import re
from itertools import pairwise

from core.locales import spanish

OS_LOADS = frozenset({"OSLoadContext", "__OSSetAndLoadContext", "OSLoadCoroutine"})
OS_SAVES = frozenset({"OSSaveContext", "OSSaveCoroutine"})
OS_CONTINUATIONS = 2


def os_load(library, name):
    return library.lower().removesuffix(".rpl") == "coreinit" and name in OS_LOADS


def os_monitor(library, name):
    return (
        library.lower().removesuffix(".rpl") == "coreinit"
        and (name == "OSSetPerformanceMonitor" or re.fullmatch(r"PPCM[ft](?:mmcr[01]|pmc[1-4])", name) is not None)
    )


def context_routes(program, entries):
    """Find address-taken imports and one-instruction tail wrappers."""
    indirect = frozenset(
        name
        for lib, name, _, _ in program.import_data.values()
        if lib.lower().removesuffix(".rpl") == "coreinit" and name in OS_LOADS | OS_SAVES
    )
    wrappers = {
        pc: name
        for pc, (lib, name, _) in program.import_calls.items()
        if lib.lower().removesuffix(".rpl") == "coreinit"
        and name in OS_SAVES
        and pc in entries
        and program.in_text(pc)
        and not pc & 3
        and program.word(pc) & 0xFC000001 == 0x48000000
    }
    return indirect, wrappers


def needs_retranslation(code, module):
    """Only revisit code compiled without a required context or counter bridge."""
    manifest = code / "translation.json"
    if not any(
        os_load(library, name) or os_monitor(library, name)
        for library, names in module.get("imports", {}).items()
        for name in names
    ) or not manifest.is_file():
        return False
    try:
        info = json.loads(manifest.read_bytes())
    except (OSError, ValueError):
        return False  # Existing integrity checks still handle damaged projects.
    if (
        not isinstance(info, dict)
        or info.get("sha256") != module.get("sha256")
        or info.get("os_continuations") == OS_CONTINUATIONS
    ):
        return False
    if any(
        os_load(library, name)
        for library, names in module.get("imports", {}).items()
        for name in names
    ):
        if info.get("os_continuations") != 1:
            return True
        # Version one already bridges direct calls. Preserve those builds
        # when neither indirect calls nor tail-save wrappers are present.
        if any(
            _INDIRECT.search(data) or _TAIL.search(data) or b"MUSTTAIL return imp_coreinit_OSSave" in data
            for data in (source.read_bytes() for source in code.glob("code_*.c"))
        ):
            return True
    if not any(
        os_monitor(library, name)
        for library, names in module.get("imports", {}).items()
        for name in names
    ):
        return False
    # A title writing monitor controls without ever reading a monitor SPR
    # needs only the new native handler, never a new guest translation.
    return any(
        _MONITOR_READ.search(data) or b"nexo_read_monitor(" in data or b"imp_coreinit_PPCMfpmc" in data
        for data in (source.read_bytes() for source in code.glob("code_*.c"))
    )


def identify(program):
    """Require the named pair, its LR/SP save convention and a real return."""
    entries = {}
    for symbol in program.rpx.symbols:
        if (
            symbol.type == 2
            and symbol.name in ("setjmp", "longjmp")
            and symbol.section is program.text
            and symbol.size >= 12
            and not (symbol.size | symbol.value) & 3
            and program.in_text(symbol.value)
            and program.in_text(symbol.value + symbol.size - 4)
        ):
            entries.setdefault(symbol.name, set()).add((symbol.value, symbol.size))
    if len(entries) != 2 or any(len(group) != 1 for group in entries.values()):
        return None
    start, size = next(iter(entries["setjmp"]))
    restore, length = next(iter(entries["longjmp"]))
    if start < restore + length and restore < start + size:
        return None
    if hasattr(program, "call_targets") and start not in program.call_targets:
        return None
    if tuple(program.word(start + i) for i in (0, 4, 8)) != (
        0x7C0802A6,
        0x90030000,
        0x90230004,
    ):
        return None
    end = restore + length - 4
    if length > 4096 or program.word(end) != 0x4E800020:
        return None
    words = [program.word(i) for i in range(restore, end, 4)]
    if 0x803F0004 not in words or not any(
        pair == (0x801F0000, 0x7C0803A6) for pair in pairwise(words)
    ):
        return None
    return start, restore, end


# The jump buffer contains host pointers. It stays entirely on the host stack.
# The guest runtime itself saves/restores its registers and supplies the PPC
# return value, including the zero-to-one conversion. Only redirect the host
# return path, and only to a currently live call at the restored SP and LR.
_HELPERS = b"""
#include <setjmp.h>
typedef struct NexoJump {
    jmp_buf continuation;
    struct NexoJump* volatile previous;
    Cpu* cpu;
    uint32_t sp, lr, kind, image;
} NexoJump;
extern void** nexo_context_slot(void);
extern void nexo_context_missing(Cpu*) __attribute__((noreturn));
typedef struct { void* initial; } NexoScope;
static inline void nexo_leave(NexoScope* frame) {
    *nexo_context_slot() = frame->initial;
}
static inline void nexo_push(Cpu* c, NexoJump* env) {
    void** top = nexo_context_slot();
    NexoJump* first = *top;
    if (first != env) {
        for (NexoJump* p = first; p; p = p->previous) {
            if (p->previous == env) {
                p->previous = env->previous;
                break;
            }
        }
        env->previous = first;
        *top = env;
    }
    env->cpu = c;
    env->sp = c->r[1];
    env->lr = c->lr;
    env->kind = 0;
    env->image = 0;
}
static inline __attribute__((noreturn)) void nexo_resume(Cpu* c) {
    void** top = nexo_context_slot();
    for (NexoJump* p = *top; p; p = p->previous) {
        if (!p->kind && p->cpu == c && p->sp == c->r[1] && p->lr == c->lr) {
            *top = p;
            longjmp(p->continuation, 1);
        }
    }
    nexo_context_missing(c);
}
"""

# The native bridge may exchange stacks but always returns through the
# calling HLE before this C unit resumes a live frame. It never jumps across
# a C++ guard, and guest data cannot supply a host jump buffer.
_OS_HELPERS = b"""
typedef void* (*NexoFind)(void*, Cpu*, uint32_t, uint32_t, uint32_t, uint32_t);
extern void* nexo_context_request(Cpu*, PpcFunc, NexoFind);
static void* nexo_find_os(void* top, Cpu* c, uint32_t kind, uint32_t image,
                          uint32_t sp, uint32_t pc) {
    for (NexoJump* p = top; p; p = p->previous) {
        if (p->cpu == c && p->kind == kind && p->image == image)
            return (p->sp == sp && p->lr == pc) ? p : 0;
    }
    return 0;
}
static inline __attribute__((noreturn)) void nexo_load_os(Cpu* c, PpcFunc fn) {
    NexoJump* p = nexo_context_request(c, fn, nexo_find_os);
    if (p) {
        *nexo_context_slot() = p;
        longjmp(p->continuation, 1);
    }
    nexo_context_missing(c);
}
"""

# Only calls to known coreinit imports can reach a native continuation.
# Each save site has a fixed caller frame. Dynamic stack allocation breaks
# platform unwinding and would allow a repeated call in a loop to grow it.
_POINTER_HELPERS = b"""
extern uint32_t nexo_context_indirect(uint32_t, PpcFunc*);
"""
_POINTER_CALL = b"""{
        PpcFunc service;
        uint32_t kind = t >= 0xC0000000u ? nexo_context_indirect(t, &service) : 0;
        if (__builtin_expect(!kind, 1)) { PPC_ICALL(c, t); }
        else if (kind == 3) { nexo_load_os(c, service); }
        else {
            NexoJump* j = &%s;
            nexo_push(c, j);
            j->kind = kind;
            j->image = c->r[3];
            if (setjmp(j->continuation) == 0) {
                service(c);
                if (c->r[3]) j->image = 0;
            }
        }
    }"""
_POINTER_LOAD = (
    b"{ PpcFunc service; if (t >= 0xC0000000u && nexo_context_indirect(t, &service) == 3) "
    b"nexo_load_os(c, service); else { PPC_ICALL(c, t); } }"
)
_INDIRECT = re.compile(rb"(?<=c->pc = t; )PPC_ICALL\(c, t\);")
_TAIL = re.compile(rb"(?<=c->pc = c->ctr; )MUSTTAIL return (?:ppc_dispatch\(c\)|PPC_IJUMP\(c\)\(c\));")
_POINTER_TAIL = (
    b"{ PpcFunc service; if (c->pc >= 0xC0000000u && "
    b"nexo_context_indirect(c->pc, &service) == 3) nexo_load_os(c, service); "
    rb"\g<0> }"
)
_WRAPPER = re.compile(rb"(c->lr = 0x[0-9A-F]{8}u; )(f_([0-9A-F]{8})\(c\);)")
_OS_SAVE = re.compile(
    rb"(c->lr = 0x[0-9A-F]{8}u; )(imp_coreinit_OSSave(Context|Coroutine)\(c\);)"
)
_OS_LOAD = re.compile(
    rb"(?:MUSTTAIL return )?\b(imp_coreinit_(?:OSLoadContext|__OSSetAndLoadContext|OSLoadCoroutine))\(c\);"
)
_MONITOR_READ = re.compile(
    rb"(c->r\[(?:[0-9]|[12][0-9]|3[01])\] = )0; /\* mfspr (93[678]|94[012]) \*/"
)

_FUNCTION = re.compile(
    rb"^void f_[A-F0-9]{8}\(Cpu\* __restrict c\) \{\r?\n.*?^\}",
    re.MULTILINE | re.DOTALL,
)

# Group the translator's one-line PPC records into straight-line runs.
# Calls, labels and non-fallthrough instructions always end a run. Keep
# count records compact and split before any of the four bytes overflows.
_INSTRUCTION = re.compile(rb"/\* [0-9A-F]{8}: ([0-9A-F]{8}) \*/\r?\n?$")
_PMC_READ = re.compile(rb"(?:/\* mfspr (?:93[78]|94[12]) \*/|imp_coreinit_PPCMfpmc[1-4]\()")


def _monitor_blocks(body):
    rows = []
    counts = 0

    def flush():
        nonlocal counts
        if counts:
            rows.append(
                b"    if (__builtin_expect(c->pad_[0] != 0, 0)) nexo_monitor_block(0x%08Xu);\n"
                % counts
            )
            counts = 0

    for row in body.splitlines(keepends=True):
        instruction = _INSTRUCTION.search(row)
        if not instruction:
            flush()
            rows.append(row)
            continue
        word = int(instruction[1], 16)
        op, xo = word >> 26, (word >> 1) & 1023
        # A counter read observes the instructions before the read itself.
        if op == 31 and xo == 339:
            flush()
            rows.append(row)
            counts = 1
            continue
        counts += 1
        if 32 <= op <= 55 or op in (56, 57, 60, 61):
            counts += 1 << 8
        elif op == 31:
            if xo in (20, 23, 55, 87, 119, 150, 151, 183, 215, 247, 279, 311, 343,
                      375, 407, 439, 534, 535, 567, 599, 631, 662, 663, 695, 727,
                      759, 790, 918):
                counts += 1 << 8
            elif xo == 854:
                counts += 1 << 16
            elif xo == 598:
                counts += 1 << 24
        if op in (16, 18, 19) or counts & 255 == 255 or b"ppc_unimplemented(" in row:
            flush()
        rows.append(row)
    flush()
    return b"".join(rows)


def adapt(folder, pair, *, os_context=False, monitor=False, indirect=frozenset(), wrappers=None):
    if not pair and not os_context and not monitor:
        return []
    start, restore, end = pair or (0, 0, 0)
    call = b"f_%08X(c);" % start
    target = b"void f_%08X(" % restore
    ending = b"return; /* %08X: 4E800020 */" % end
    invocation = re.compile(rb"(c->lr = 0x[0-9A-F]{8}u; )" + re.escape(call))
    modified = []
    saved = resumed = 0
    count_events = monitor and any(
        _PMC_READ.search(source.read_bytes()) for source in folder.glob("code_*.c")
    )

    def function(match):
        nonlocal saved, resumed
        body = match[0]
        if count_events:
            body = _monitor_blocks(body)
        if monitor and b"/* mfspr " in body:
            body = _MONITOR_READ.sub(rb"\1nexo_read_monitor(\2);", body)
        if pair and body.startswith(target) and ending in body:
            resumed += 1
            body = body.replace(ending, b"nexo_resume(c);", 1)
        if os_context and b"imp_coreinit_" in body:
            body = _OS_LOAD.sub(rb"nexo_load_os(c, \1);", body)
        frames = []

        def place(site, os_save=False, wrapper=None):
            nonlocal saved
            if not os_save:
                saved += 1
            env = b"nexo_j%d" % len(frames)
            frames.append(b"    NexoJump " + env + b";\n")
            setup = b""
            if os_save:
                kind = 2 if wrapper == "OSSaveCoroutine" or site[3] == b"Coroutine" else 1
                setup = b"%s.kind = %d; %s.image = c->r[3]; " % (env, kind, env)
            return (
                site[1]
                + b"nexo_push(c, &"
                + env
                + b"); "
                + setup
                + b"if (setjmp("
                + env
                + b".continuation) == 0) { "
                + (site[2] if os_save else call)
                + (b" if (c->r[3]) %s.image = 0;" % env if os_save else b"")
                + b" }"
            )

        if pair and call in body:
            body = invocation.sub(place, body)
        if os_context and b"imp_coreinit_OSSave" in body:
            body = _OS_SAVE.sub(lambda site: place(site, True), body)
        if os_context and wrappers:
            def save_wrapper(site):
                name = wrappers.get(int(site[3], 16))
                return place(site, True, name) if name else site[0]
            body = _WRAPPER.sub(save_wrapper, body)
        if os_context and indirect:
            def save_pointer(_site):
                env = b"nexo_j%d" % len(frames)
                frames.append(b"    NexoJump " + env + b";\n")
                return _POINTER_CALL % env
            if indirect & OS_LOADS:
                body = _TAIL.sub(_POINTER_TAIL, body)
            body = _INDIRECT.sub(save_pointer if indirect & OS_SAVES else _POINTER_LOAD, body)
        if not frames:
            return body
        head, rest = body.split(b"\n", 1)
        # A caller owning a jump buffer must keep its stack frame alive.
        return (
            b'#pragma push_macro("MUSTTAIL")\n#undef MUSTTAIL\n#define MUSTTAIL\n'
            + head
            + b"\n"
            + b"    NexoScope scope __attribute__((cleanup(nexo_leave))) = {*nexo_context_slot()};\n"
            + b"".join(frames)
            + rest
            + b'\n#pragma pop_macro("MUSTTAIL")'
        )

    for path in sorted(folder.glob("code_*.c")):
        raw = path.read_bytes()
        if not (
            (pair and (call in raw or target in raw))
            or (os_context and (b"imp_coreinit_" in raw or indirect or wrappers))
            or count_events or (monitor and b"/* mfspr " in raw)
        ):
            continue
        result = _FUNCTION.sub(function, raw)
        if result == raw:
            continue
        head, body = result.split(b"\n", 1)
        helpers = b""
        if b"nexo_monitor_block(" in body:
            helpers += b"extern void nexo_monitor_block(uint32_t);\n"
        if b"nexo_read_monitor(" in body:
            helpers += b"extern uint32_t nexo_read_monitor(uint32_t);\n"
        if any(s in body for s in (b"nexo_push(", b"nexo_resume(", b"nexo_load_os(")):
            helpers += _HELPERS
        if b"nexo_load_os(" in body:
            helpers += _OS_HELPERS
        if b"nexo_context_indirect(" in body:
            helpers += _POINTER_HELPERS
        path.write_bytes(head + b"\n" + helpers + body)
        modified.append(path.name)
    if saved and resumed != 1:
        raise ValueError(spanish("diagnostics", "jump_context.missing_context"))
    if resumed and not saved:
        raise ValueError(spanish("diagnostics", "jump_context.invalid_context"))
    return modified
