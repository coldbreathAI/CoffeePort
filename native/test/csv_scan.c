// Linux only. Check both the bounded scan and the translated field reader.
#include "ppc.h"
#include "nexo_csv.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>

enum { BASE = 0x10000000, CAP = 0x40000, SIZE = 0x80000 };
static unsigned scan_tests, field_tests;

// Same sequence of register updates and branches as the generated loop.
static unsigned scan(Cpu* c, int fast) {
    unsigned steps = 0;
    do {
        if (fast) nexo_csv_skip(c, 8, 12, 0);
        ++steps;
        ++c->r[8];
        cr_set_s(c, 0, (int32_t)c->r[8], (int32_t)c->r[0]);
        ++c->r[12];
        if (c->cr[1]) {
            c->r[8] = 0;
            break;
        }
        c->r[11] = ld8(c->r[12]);
        cr_set_s(c, 0, (int32_t)c->r[11], 0);
    } while (!c->cr[2]);
    return steps;
}

static void check_scan(unsigned n, unsigned initial, unsigned cap) {
    Cpu slow = {0}, fast;
    slow.r[8] = initial;
    slow.r[0] = cap;
    slow.r[12] = BASE + 97;
    slow.r[11] = 0xCD;
    slow.xer_so = 1;
    fast = slow;
    memset(ppc_ptr(slow.r[12]), 0xAD, n);
    st8(slow.r[12] + n, 0);
    unsigned a = scan(&slow, 0);
    unsigned b = scan(&fast, 1);
    assert(memcmp(&slow, &fast, sizeof fast) == 0);
    if (!initial && cap == CAP && n <= CAP) assert(b == 1);
    else assert(a == b);
    ++scan_tests;
}

#ifdef NEXO_TEST_PAIR
static unsigned callbacks;
#undef PPC_ENTER
#undef PPC_ICALL
#undef MUSTTAIL
#define PPC_ENTER(addr) ((void)0)
#define PPC_ICALL(cpu, target) do { assert((target) == 1 && callbacks < 2048); ++callbacks; } while (0)
#define MUSTTAIL
static void f_021CC850(Cpu* c) { (void)c; abort(); }
#include "csv_pair.h"

static void check_field(const char* line, unsigned at) {
    Cpu a = {0}, b;
    a.r[1] = BASE + 0x2000;
    a.r[3] = BASE + 0x100;
    a.r[4] = BASE + 0x200;
    a.r[5] = at;
    a.lr = 0x12345678;
    a.xer_so = 1;
    b = a;
    unsigned src = BASE + 0x3100, out = BASE + 0x400;
    memset(ppc_ptr(BASE), 0xCD, 0x3000);
    st32(a.r[3], out);
    st32(a.r[4], src);
    st32(a.r[3]+4, BASE + 0x300);
    st32(a.r[4]+4, BASE + 0x300);
    st32(BASE + 0x314, 1);
    strcpy((char*)ppc_ptr(src), line);

    unsigned char before[0x3000], result[0x3000];
    memcpy(before, ppc_ptr(BASE), sizeof before);
    callbacks = 0;
    original(&a);
    unsigned expected = callbacks;
    memcpy(result, ppc_ptr(BASE), sizeof result);
    memcpy(ppc_ptr(BASE), before, sizeof before);
    callbacks = 0;
    accelerated(&b);
    assert(expected == callbacks);
    assert(memcmp(&a, &b, sizeof a) == 0);
    assert(memcmp(result, ppc_ptr(BASE), sizeof result) == 0);
    assert(strcmp(line, (char*)ppc_ptr(src)) == 0);
    ++field_tests;
}
#endif

int main(void) {
    assert(mmap(ppc_ptr(BASE), SIZE, PROT_READ | PROT_WRITE,
                MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == ppc_ptr(BASE));
    for (unsigned n = 1; n <= 130; ++n) check_scan(n, 0, CAP);
    check_scan(4095, 0, CAP);
    check_scan(4096, 0, CAP);
    check_scan(4097, 0, CAP);
    check_scan(CAP - 1, 0, CAP);
    check_scan(CAP, 0, CAP);
    check_scan(CAP + 1, 0, CAP);
    check_scan(17, 1, CAP);
    check_scan(17, 0, 10);
    check_scan(17, 0, 40);
    Cpu c = {0};
    c.r[0] = CAP;
    const unsigned invalid[] = {0, BASE-1, 0x50000000u-CAP, 0xFFFFFFFFu};
    for (unsigned i = 0; i < sizeof invalid / sizeof *invalid; ++i) {
        c.r[12] = invalid[i];
        nexo_csv_skip(&c, 8, 12, 0);
        assert(c.r[8] == 0 && c.r[12] == invalid[i]);
        ++scan_tests;
    }
#ifdef NEXO_TEST_PAIR
    check_field("hello,world\r\n", 0);
    check_field("hello,world\r\n", 6);
    check_field("\"hello\",world\r\n", 0);
    check_field(",,,\r\n", 0);
    check_field("1234,-0.425,ending\r\n", 5);
    check_field("word\r\n", 0);
    check_field("\xC3\xB1,458\r\n", 0);
    for (unsigned i = 1; i <= 96; ++i) {
        char buf[128];
        memset(buf, 'A' + i % 26, i);
        strcpy(buf+i, ",next\r\n");
        check_field(buf, 0);
    }
#endif
    printf("OK: %u bounded scans, %u differential CSV cases\n", scan_tests, field_tests);
    return 0;
}
