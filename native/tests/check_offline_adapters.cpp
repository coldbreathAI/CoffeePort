// SPDX-License-Identifier: MPL-2.0
// Exercise the generated bodies and registrations without mapping any guest data.
#include <cassert>
#include <map>
#include <string>
#include "../src/runtime.h"

using Key = std::pair<std::string, std::string>;
static std::map<Key, PpcFunc> entries;
HleReg::HleReg(const char* l, const char* n, PpcFunc f) : lib(l), name(n), fn(f) {
    assert(entries.emplace(Key{l, n}, f).second);
}

// fs.cpp records the FS completion. Its client and block layout are tested in
// check_offline_extensions.cpp. Here we verify each call reaches that path once.
static unsigned completions;
constexpr int32_t FS_NOT_FOUND = -6;
static void fs_result(Cpu* c, int32_t status) {
    assert(status == FS_NOT_FOUND);
    ++completions;
    ret(c, status);
}
#undef HLE_CALL_MARK
#undef HLE_BODY_CALL
#define HLE_CALL_MARK(c, name)
#define HLE_BODY_CALL(lib, name, c) hle_impl_##lib##_##name(c)
#include "../src/hle/offline_adapters.inc"
#define COFFEE_OTHER_SAVES
#include "../src/hle/offline_adapters.inc"
#undef COFFEE_OTHER_SAVES

int main() {
    const std::map<std::string, uint32_t> expected = {
        {"nn_acp", uint32_t(-1800)}, {"nn_ac", 0xa0d00000},
        {"nsysnet", 2}, {"nn_save", uint32_t(-6)},
    };
    assert(entries.size() == 35);
    for (const auto& [key, fn] : entries) {
        for (auto sentinel : {0u, 0xffffffffu}) {
            Cpu cpu{};
            for (auto& word : cpu.r) word = sentinel;
            const auto before = completions;
            fn(&cpu);
            assert(cpu.r[3] == expected.at(key.first));
            for (int i = 0; i < 32; ++i)
                if (i != 3) assert(cpu.r[i] == sentinel);
            assert(completions == before + (key.first == "nn_save"));
        }
    }
}
