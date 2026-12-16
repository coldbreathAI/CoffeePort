// Host test. Link with native/src/hle/offline_olv.cpp and include native/include.
#include "../src/runtime.h"
#include <cassert>
#include <cstring>
#include <string_view>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#endif

namespace {
struct Entry { const char* name; PpcFunc fn; };
Entry entries[19];
unsigned count, allocations;
constexpr uint32_t base = mem::kRuntimeStart;
constexpr uint32_t object = base + 0x200;
constexpr uint32_t image = base + 0x300;
constexpr uint32_t written = base + 0x400;
constexpr size_t span = 0x10000;
}  // namespace

HleReg::HleReg(const char* lib, const char* name, PpcFunc fn) {
    assert(!std::strcmp(lib, "nn_olv") && count < 19);
    for (unsigned i = 0; i < count; ++i) assert(std::strcmp(entries[i].name, name));
    entries[count++] = {name, fn};
}

uint32_t mem::runtime_alloc(uint32_t size, uint32_t align) {
    assert(allocations == 0 && size <= 256 && !(base % align));
    ++allocations;
    return base;
}

int main() {
    assert(count == 19);
    auto* memory = mem::ptr(base);
#ifdef _WIN32
    void* page = VirtualAlloc(memory, span, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
#else
    void* page = mmap(memory, span, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
#endif
    assert(page == memory);
    std::memset(memory, 0xA5, span);
    unsigned strings = 0, downloads = 0, dates = 0, empty = 0, constructors = 0, unavailable = 0;
    for (auto [name, call] : entries) {
        std::string_view api(name);
        Cpu cpu{};
        cpu.r[3] = object;
        cpu.r[4] = image;
        cpu.r[5] = written;
        cpu.r[6] = 128;
        call(&cpu);
        if (api.starts_with("GetMiiNickname") || api.starts_with("GetPostId") || api.starts_with("GetTopicTag")) {
            assert(cpu.r[3] == base && ld8(base) == 0 && ld16(base) == 0);
            ++strings;
        } else if (api.starts_with("GetPostDate")) {
            assert(cpu.r[3] == 0 && cpu.r[4] == 0);
            ++dates;
        } else if (api.starts_with("DownloadExternalImageData")) {
            assert(cpu.r[3] == 0xA0000000u && ld32(written) == 0);
            for (uint32_t invalid : {0u, 0x02010000u, 0xc0000000u, written + 1, 0xfffffffeu}) {
                cpu.r[3] = object;
                cpu.r[5] = invalid;
                call(&cpu);
                assert(cpu.r[3] == 0xA0000000u);
            }
            ++downloads;
        } else if (api.starts_with("Get") || api.starts_with("TestFlags")) {
            assert(cpu.r[3] == 0);
            ++empty;
        } else if (api.starts_with("__ct__")) {
            assert(cpu.r[3] == object);
            ++constructors;
        } else {
            assert(cpu.r[3] == 0xA0000000u);
            ++unavailable;
        }
    }
    assert(allocations == 1 && strings == 3 && downloads == 1 && dates == 1);
    assert(empty == 5 && constructors == 2 && unavailable == 7);
    for (size_t i = 0; i < span; ++i) {
        bool cleared = i < 256 || (base + i >= written && base + i < written + 4);
        assert(memory[i] == (cleared ? 0 : 0xA5));
    }
#ifdef _WIN32
    VirtualFree(page, 0, MEM_RELEASE);
#else
    munmap(page, span);
#endif
    std::puts("19 offline nn_olv functions passed");
}
