#include "ppc.h"
// Synthetic direct-call spellings emitted by the PPC translator. The test
// adapts this source before compiling it as C and linking it with real HLEs.
#include <assert.h>
#ifndef __clang__
#undef MUSTTAIL
#define MUSTTAIL
#endif
extern void imp_coreinit_OSSaveContext(Cpu*);
extern void imp_coreinit_OSSaveCoroutine(Cpu*);
extern void imp_coreinit_OSLoadContext(Cpu*);
extern void imp_coreinit___OSSetAndLoadContext(Cpu*);
extern void imp_coreinit_OSLoadCoroutine(Cpu*);
extern void edit_registers(Cpu*);

void f_02001000(Cpu* __restrict c) {
    c->r[3] = 0x10000;
    c->lr = 0x02001004u; imp_coreinit_OSSaveContext(c);
    if (c->r[3] == 0) {
        edit_registers(c);
        c->r[3] = 0x10000;
        if (c->r[5]) {
            MUSTTAIL return imp_coreinit___OSSetAndLoadContext(c);
        }
        c->lr = 0x02001010u; imp_coreinit_OSLoadContext(c);
    }
    assert(c->r[3] == 17);
}

void f_02002000(Cpu* __restrict c) {
    c->r[3] = 0x10000;
    c->lr = 0x02002004u; imp_coreinit_OSSaveCoroutine(c);
    if (c->r[3] == 0) {
        c->r[3] = 0x10400;
        c->r[4] = 77;
        c->lr = 0x02002008u; imp_coreinit_OSLoadCoroutine(c);
    }
    assert(c->r[1] == 0x20000 && c->r[31] == 51);
    if (c->r[3] == 5) {
        c->r[3] = 0x10400;
        c->r[4] = 23;
        MUSTTAIL return imp_coreinit_OSLoadCoroutine(c);
    }
    assert(c->r[3] == 6);
}

void f_02003000(Cpu* __restrict c) {
    assert(c->r[3] == 77 && c->r[1] == 0x1fc00);
    c->r[31] = 149;
    c->r[3] = 0x10400;
    c->lr = 0x02003004u; imp_coreinit_OSSaveCoroutine(c);
    assert(c->r[31] == 149 && c->r[1] == 0x1fc00);
    assert(c->r[3] == 0 || c->r[3] == 23);
    c->r[4] = c->r[3] == 0 ? 5 : 6;
    c->r[3] = 0x10000;
    MUSTTAIL return imp_coreinit_OSLoadCoroutine(c);
}

void f_02004000(Cpu* __restrict c) {
    c->r[3] = 0x10000;
    MUSTTAIL return imp_coreinit_OSLoadContext(c);
}
void f_02005000(Cpu* __restrict c) {
    c->r[3] = 0; /* mfspr 936 */
    c->r[4] = 0; /* mfspr 937 */
    c->r[5] = 0; /* mfspr 938 */
    c->r[6] = 0; /* mfspr 939 */
    c->r[7] = 0; /* mfspr 940 */
    c->r[8] = 0; /* mfspr 941 */
    c->r[9] = 0; /* mfspr 942 */
}
void f_02006000(Cpu* __restrict c) {
    c->r[3] = 0x10000;
    c->lr = 0x02006004u; imp_coreinit_OSSaveContext(c);
    if (!c->r[3]) {
        c->r[3] = 0x10400;
        MUSTTAIL return imp_coreinit___OSSetAndLoadContext(c);
    }
    assert(c->r[3] == 0x10000);
}
void f_02007000(Cpu* __restrict c) {
    assert(c->r[1] == 0x1fc00 && c->r[3] == 91);
    c->r[3] = 0x10000;
    MUSTTAIL return imp_coreinit___OSSetAndLoadContext(c);
}
void f_02008000(Cpu* __restrict c) {
    c->r[3] = 0x10400;
    MUSTTAIL return imp_coreinit_OSLoadCoroutine(c);
}
void f_02009000(Cpu* __restrict c) {
    c->r[3] = 0x10000;
    { uint32_t t = c->ctr; c->lr = 0x02009004u; c->pc = t; PPC_ICALL(c, t); }
    if (c->r[3] == 0) {
        edit_registers(c);
        c->r[3] = 0x10000;
        c->ctr = 0xc0000020;
        c->pc = c->ctr; MUSTTAIL return ppc_dispatch(c);
    }
    assert(c->r[3] == 17);
}
void f_0200A000(Cpu* __restrict c) {
    MUSTTAIL return imp_coreinit_OSSaveCoroutine(c);
}
void f_0200B000(Cpu* __restrict c) {
    c->r[3] = 0x10000;
    c->lr = 0x0200B004u; f_0200A000(c);
    if (!c->r[3]) {
        c->r[3] = 0x10000;
        c->r[4] = 99;
        c->ctr = 0xc2000008;
        { uint32_t t = c->ctr; c->lr = 0x0200B008u; c->pc = t; PPC_ICALL(c, t); }
    }
    assert(c->r[3] == 99);
}
void f_0200C000(Cpu* __restrict c) {
    for (c->r[30] = 0; c->r[30] < 20000; ++c->r[30]) {
        c->r[3] = 0x10000;
        { uint32_t t = c->ctr; c->lr = 0x0200C004u; c->pc = t; PPC_ICALL(c, t); }
        if (c->r[3]) return;
    }
    c->r[3] = 0x10000;
    c->r[4] = 23;
    MUSTTAIL return imp_coreinit_OSLoadCoroutine(c);
}
// A synthetic register stands in for the test word in this C translation.
void f_0200D000(Cpu* __restrict c) {
    c->r[3] = c->r[9]; /* 0200D000: 80680000 */
    if (c->r[6]) { goto L_0200D010; } /* 0200D004: 4082000C */
    c->r[9] = c->r[3]; /* 0200D008: 90680000 */
    __atomic_thread_fence(__ATOMIC_SEQ_CST); /* 0200D00C: 7C0004AC */
L_0200D010: ;
    __atomic_thread_fence(__ATOMIC_SEQ_CST); /* 0200D010: 7C0006AC */
    c->r[4] = 0; /* mfspr 937 */ /* 0200D014: 7C89EAA6 */
    return; /* 0200D018: 4E800020 */
}
