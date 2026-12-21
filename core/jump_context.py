"""Keep a matching host continuation for Green Hills PPC setjmp / longjmp."""

import re
from itertools import pairwise

from core.locales import spanish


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
    struct NexoJump* previous;
    Cpu* cpu;
    uint32_t sp, lr;
} NexoJump;
extern void** nexo_context_slot(void);
extern void nexo_context_missing(Cpu*) __attribute__((noreturn));
typedef struct { void* initial; } NexoScope;
static inline void nexo_leave(NexoScope* frame) {
    *nexo_context_slot() = frame->initial;
}
static inline void nexo_push(Cpu* c, NexoJump* env) {
    void** top = nexo_context_slot();
    NexoJump* p = *top;
    while (p && p != env) p = p->previous;
    if (!p) {
        env->previous = *top;
        *top = env;
    }
    env->cpu = c;
    env->sp = c->r[1];
    env->lr = c->lr;
}
static inline __attribute__((noreturn)) void nexo_resume(Cpu* c) {
    void** top = nexo_context_slot();
    for (NexoJump* p = *top; p; p = p->previous) {
        if (p->cpu == c && p->sp == c->r[1] && p->lr == c->lr) {
            *top = p;
            longjmp(p->continuation, 1);
        }
    }
    nexo_context_missing(c);
}
"""

_FUNCTION = re.compile(
    rb"^void f_[A-F0-9]{8}\(Cpu\* __restrict c\) \{\r?\n.*?^\}",
    re.MULTILINE | re.DOTALL,
)


def adapt(folder, pair):
    if not pair:
        return []
    start, restore, end = pair
    call = b"f_%08X(c);" % start
    target = b"void f_%08X(" % restore
    ending = b"return; /* %08X: 4E800020 */" % end
    invocation = re.compile(rb"(c->lr = 0x[0-9A-F]{8}u; )" + re.escape(call))
    modified = []
    saved = resumed = 0

    def function(match):
        nonlocal saved, resumed
        body = match[0]
        if body.startswith(target) and ending in body:
            resumed += 1
            return body.replace(ending, b"nexo_resume(c);", 1)
        if call not in body or not invocation.search(body):
            return body
        frames = []

        def place(site):
            nonlocal saved
            saved += 1
            env = b"nexo_j%d" % len(frames)
            frames.append(b"    NexoJump " + env + b";\n")
            return (
                site[1]
                + b"nexo_push(c, &"
                + env
                + b"); if (setjmp("
                + env
                + b".continuation) == 0) { "
                + call
                + b" }"
            )

        body = invocation.sub(place, body)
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
        if call not in raw and target not in raw:
            continue
        result = _FUNCTION.sub(function, raw)
        if result == raw:
            continue
        head, body = result.split(b"\n", 1)
        path.write_bytes(head + b"\n" + _HELPERS + body)
        modified.append(path.name)
    if saved and resumed != 1:
        raise ValueError(spanish("diagnostics", "jump_context.missing_context"))
    if resumed and not saved:
        raise ValueError(spanish("diagnostics", "jump_context.invalid_context"))
    return modified
