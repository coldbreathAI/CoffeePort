// Optional Linux AArch64 test. No Switch SDK runtime, host libc or game data.
// From the project root (devkitA64 and QEMU user mode on PATH):
// aarch64-none-elf-g++ -O3 -march=armv8-a+crc+crypto -mtune=cortex-a57 -std=c++20
//   -ffreestanding -nostdlib -static -Wl,-e,_start native/tests/check_index_stream_arm.cpp
//   -lc -o check-arm
// qemu-aarch64-static ./check-arm
#include "../src/gfx/deko/index_stream.h"

#if !defined(__aarch64__) || !defined(__ARM_NEON)
#error This check must exercise the AArch64 SIMD path
#endif

constexpr unsigned capacity = 32u << 20;
constexpr unsigned page = 65536;
alignas(page) static uint8_t source[capacity + page * 2];
alignas(page) static uint8_t target[capacity + page * 2];

// The final 64 KiB of each array is inaccessible. Any vector operation
// extending beyond the end of the last case's buffer faults under QEMU.
static bool protect(void* p) {
    register void* addr asm("x0") = p;
    register long length asm("x1") = page;
    register long permissions asm("x2") = 0;
    register long syscall asm("x8") = 226;  // Linux AArch64 mprotect
    asm volatile("svc #0" : "+r"(addr) : "r"(length), "r"(permissions), "r"(syscall) : "memory");
    return addr == nullptr;
}

static uint32_t seed = 332115946;
static uint32_t random_word() { return seed = 1664525u * seed + 1013904223; }

template<int Type>
__attribute__((noinline)) static int check(unsigned n, unsigned src, unsigned dst, unsigned mode, unsigned tail) {
    constexpr unsigned width = (Type == 0 || Type == 4) ? 2 : 4;
    const unsigned size = n * width;
    for (unsigned i = 0; i < size; ++i)
        source[src + i] = mode == 0 ? 255 : mode == 1 ? 0 : (random_word() >> 24);
    for (unsigned i = dst - 16; i < dst + size + tail; ++i) target[i] = 0x57;
    uint32_t lo, hi;
    index_stream::write<Type>(source + src, target + dst, n, lo, hi);

    uint32_t min = ~0u, max = 0;
    for (unsigned i = 0; i < n; ++i) {
        uint32_t value = 0;
        for (unsigned j = 0; j < width; ++j) {
            const unsigned pos = Type == 0 || Type == 1 ? j : width - 1 - j;
            uint8_t byte = source[src + i * width + pos];
            if (target[dst + i * width + j] != byte) return 1;
            value |= uint32_t(byte) << (j * 8);
        }
        min = value < min ? value : min;
        max = value > max ? value : max;
    }
    if (lo != (min == ~0u ? 0 : min) || hi != max) return 2;
    for (unsigned i = dst - 16; i < dst; ++i) if (target[i] != 0x57) return 3;
    for (unsigned i = 0; i < tail; ++i) if (target[dst + size + i] != 0x57) return 4;
    return 0;
}

static int run() {
    const unsigned end = page + capacity;
    if (!protect(source + end) || !protect(target + end)) return 9;
    for (unsigned k = 0; k < 8192; ++k) {
        const unsigned n = k < 6144 ? k % 96 : random_word() % 16385;
        const unsigned src = (k / 96) % 16, dst = 16 + 4 * ((k / 1536) % 4);
        const unsigned mode = (k + src) % 7;
        if (int rc = check<0>(n, src, dst, mode, 16)) return 10 + rc;
        if (int rc = check<4>(n, src, dst, mode, 16)) return 20 + rc;
        if (int rc = check<1>(n, src, dst, mode, 16)) return 30 + rc;
        if (int rc = check<9>(n, src, dst, mode, 16)) return 40 + rc;
    }
    for (unsigned k = 0; k < 72; ++k) {
        const unsigned n = k < 66 ? k : capacity / 2 - (71 - k);
        const unsigned m = k < 66 ? k : capacity / 4 - (71 - k);
        const unsigned a = end - n * 2, b = end - m * 4;
        if (int rc = check<0>(n, a, a, 4, 0)) return 50 + rc;
        if (int rc = check<4>(n, a, a, 4, 0)) return 60 + rc;
        if (int rc = check<1>(m, b, b, 4, 0)) return 70 + rc;
        if (int rc = check<9>(m, b, b, 4, 0)) return 80 + rc;
    }
    return 0;
}

extern "C" void _start() {
    register long status asm("x0") = run();
    register long syscall asm("x8") = 93;  // Linux AArch64 exit
    asm volatile("svc #0" :: "r"(status), "r"(syscall) : "memory");
    __builtin_unreachable();
}
