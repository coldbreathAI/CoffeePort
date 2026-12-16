// Linux test driver for the PPC guest ABI. See h264_guest.py.
#include "runtime.h"
#include <cassert>
#include <cstdarg>
#include <cstring>
#include <sys/mman.h>

#define DECLARE(name) extern "C" void imp_h264_H264DEC##name(Cpu*)
DECLARE(MemoryRequirement);
DECLARE(CheckMemSegmentation);
DECLARE(InitParam);
DECLARE(SetParam_USER_MEMORY);
DECLARE(SetParam_FPTR_OUTPUT);
DECLARE(SetParam_OUTPUT_PER_FRAME);
DECLARE(Open);
DECLARE(Begin);
DECLARE(SetBitstream);
DECLARE(Execute);
DECLARE(End);
DECLARE(Close);
DECLARE(GetImageSize);

static Cpu cpu{};
static constexpr uint32_t base = mem::kMem2Start, work = base + 256, data = base + 8192;
static constexpr uint32_t output = base + (8u << 20), slot = 6u << 20, slots = 16;
static uint32_t width, height, submitted, received;
static std::vector<bool> seen;
static uint32_t invoke(PpcFunc fn, std::initializer_list<uint32_t> args) {
    std::copy(args.begin(), args.end(), cpu.r + 3);
    fn(&cpu);
    return cpu.r[3];
}
#define CALL(name, ...) invoke(imp_h264_H264DEC##name,{__VA_ARGS__})

HleReg::HleReg(const char* l, const char* n, PpcFunc f):lib(l),name(n),fn(f){}
void log_msg(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}
uint32_t guest_call(Cpu* c, uint32_t fn, std::initializer_list<uint32_t> args) {
    assert(c == &cpu && fn == 0x02001000 && args.size() == 1);
    const uint32_t out = *args.begin();
    assert(ld32(out) == 1 && ld32(out + 8) == base + 64);
    const uint32_t result = ld32(ld32(out + 4));
    assert(ld32(result) == 100 && ld32(result + 0x10) == width && ld32(result + 0x14) == height);
    const double pts = ldf64(result + 8);
    const uint32_t index = uint32_t(pts);
    assert(index < submitted && pts == index + 0.125 && !seen[index]);
    seen[index] = true;
    const uint32_t addr = ld32(result + 0x44), pitch = ld32(result + 0x18);
    assert(addr == output + (index % slots) * slot && pitch == ((width + 255) & ~255u));
    for (uint32_t y = 0; y < height * 3 / 2; ++y) {
        const auto* row = mem::ptr(addr + pitch*y);
        assert(fwrite(row, 1, width, stdout) == width);
        for (uint32_t x = width; x < pitch; ++x) assert(row[x] == (y < height ? 16 : 128));
    }
    assert(ld8(addr + pitch*height*3/2) == 0x73);
    ++received;
    return 0;
}

int main() {
    void* start = mem::ptr(base);
    constexpr size_t length = output - base + slot * slots;
    assert(mmap(start, length, PROT_READ|PROT_WRITE, MAP_ANONYMOUS|MAP_PRIVATE|MAP_FIXED_NOREPLACE, -1, 0) == start);
    uint32_t profile, per_frame;
    assert(fread(&width, 4, 1, stdin) && fread(&height, 4, 1, stdin));
    assert(fread(&profile, 4, 1, stdin) && fread(&per_frame, 4, 1, stdin));
    assert(CALL(MemoryRequirement, 244, 31, width, height, base) != 0);
    assert(CALL(MemoryRequirement, profile, 31, width, height, base) == 0);
    assert(CALL(CheckMemSegmentation, 0xfffffff0, 0x100) != 0);
    assert(CALL(CheckMemSegmentation, work, ld32(base)) == 0);
    assert(CALL(InitParam, 0, work) != 0);
    assert(CALL(InitParam, ld32(base), work) == 0);
    st32(base + 4, base + 64);
    assert(CALL(SetParam_USER_MEMORY, work, base + 4) == 0);
    assert(CALL(SetParam_FPTR_OUTPUT, work, 0x02001000) == 0);
    assert(CALL(SetParam_OUTPUT_PER_FRAME, work, per_frame) == 0);
    assert(CALL(Open, work) == 0 && CALL(Begin, work) == 0);
    assert(CALL(SetBitstream, work, 0, 200) != 0);
    assert(CALL(SetBitstream, work, data, 3) != 0);
    assert(CALL(Execute, work, output) != 0);
    assert(CALL(GetImageSize, data, 4, 0, base + 8, base + 12) != 0);
    uint32_t n;
    while (fread(&n, 4, 1, stdin)) {
        assert(n > 0 && n < output - data && fread(mem::ptr(data), 1, n, stdin) == n);
        if (!submitted) {
            assert(CALL(GetImageSize, data, n, 0, base + 8, base + 12) == 0);
            assert(ld32(base + 8) == width && ld32(base + 12) == height);
        }
        cpu.f[1].ps0 = submitted + 0.125;
        assert(CALL(SetBitstream, work, data, n) == 0);
        memset(mem::ptr(data), 0x55, n);
        const uint32_t dst = output + (submitted % slots) * slot;
        const uint32_t bytes = ((width + 255) & ~255u) * height * 3 / 2;
        assert(bytes < slot);
        st8(dst + bytes, 0x73);
        ++submitted;
        seen.push_back(false);
        const uint32_t rc = CALL(Execute, work, dst);
        if (rc != 0 && rc != (0x80 | 100)) log_msg("Frame %u returned 0x%x", submitted, rc);
        assert(rc == 0 || rc == (0x80 | 100));
        if (per_frame) assert(received == submitted);
    }
    assert(CALL(End, work) == 0 && CALL(Close, work) == 0);
    assert(CALL(Begin, work) != 0);
    assert(received == submitted && received);
    assert(munmap(start, length) == 0);
}
