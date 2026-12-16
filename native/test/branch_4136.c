/* Regression for a scheduled switch in NSMBU + NSLU EU v0.
   Link the real release object. Stop at the first external case call,
   or report the guest register signature observed in both 0.1.0 logs. */
#include "ppc.h"
#include <stdint.h>
static Cpu cpu;
static uint8_t heap[0x10200000];
uint8_t *ppc_mem_base_var=heap;
static unsigned slot;
static unsigned seen;
extern void f_028362A8(Cpu *c);
extern void f_02836384(Cpu *c) __attribute__((weak));
static __attribute__((noreturn)) void finish(int code) {
    register long status __asm__("x0")=code;
    register long call __asm__("x8")=93;
    __asm__ volatile ("svc #0" : : "r"(status), "r"(call) : "memory");
    __builtin_unreachable();
}
void unexpected(void) { finish(91); }
void f_0269EF98(Cpu *c) {
    if(c->lr!=0x02836334 || ++seen!=1) finish(92);
    c->r[3]=0;
}
static void check(Cpu *c,unsigned second) {
    /* Independently derived return PCs of the first call reached from each
       original branch target. Cases zero and one share their implementation. */
    static const uint32_t ret[16]={
        0x028363E8,0x028363E8,0x028364D0,0x028365B8,
        0x028366B4,0x0283679C,0x028368CC,0x0283695C,
        0x02836A1C,0x02836AF8,0x02836B3C,0x02836B6C,
        0x02836BAC,0x02836CAC,0x02836DF0,0x02836F40
    };
    if(seen!=1 || c->lr!=ret[slot] || second!=(slot>=9)) finish(93);
    if(c->ctr!=0x02836384+slot*4)finish(94);
    finish(0);
}
void f_0269F018(Cpu *c){check(c,0);}
void f_0269F020(Cpu *c){check(c,1);}
void ppc_dispatch(Cpu *c){
    if(c->pc==0x02836384 && f_02836384) {f_02836384(c);return;}
    if(c->pc!=c->ctr || c->lr!=0x02836334 || c->r[4]!=slot*4 || c->r[3]!=0 || c->ctr!=0x02836384+slot*4)
        finish(95);
    finish(64+slot);
}
void trial(unsigned n) {
    if(n>=16)finish(96);
    slot=n;
    cpu.r[1]=0x100000;
    cpu.r[3]=0x110000;
    st32(cpu.r[3]+0x10,n);
    f_028362A8(&cpu);
    finish(97);
}
__asm__(".global _start\n_start:\nldr x0,[sp,#16]\nldrb w0,[x0]\nsub w0,w0,#65\nb trial\n");
