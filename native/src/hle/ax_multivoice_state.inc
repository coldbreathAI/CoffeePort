// SPDX-License-Identifier: MPL-2.0
// Guest AXVPBMULTI records are a view of the voice pool. A guest can inspect
// them, but changing a pointer in that memory must never transfer ownership.
// One-based slots allow a dropped channel without renumbering its neighbors.
// The mixer mutex protects all access, including voice priority callbacks.
constexpr uint32_t kMultiTag = 0x31564D41; // AMV1
constexpr unsigned kMultiSize = 0x20, kMultiChannels = 6;
struct MultiGroup {
    uint8_t count = 0;
    uint8_t slots[kMultiChannels]{};
};
struct MultiPool {
    MultiGroup groups[kMaxVoices]{};
    bool valid(unsigned limit) const {
        bool seen[kMaxVoices]{};
        for (auto& group : groups) {
            if (group.count > kMultiChannels) return false;
            bool live = false;
            for (unsigned ch = 0; ch < kMultiChannels; ++ch) {
                unsigned id = group.slots[ch];
                if (!id) continue;
                if (ch >= group.count || id > limit || id > kMaxVoices || seen[id-1])
                    return false;
                live = seen[id-1] = true;
            }
            if (group.count && !live) return false;
        }
        return true;
    }
} g_multi;
uint32_t g_multi_base = 0;
static_assert(kMaxVoices < 256);

void clear_groups() {
    g_multi = {};
    if (g_multi_base) std::memset(mem::ptr(g_multi_base), 0, kMultiSize * kMaxVoices);
}

void detach_channel(unsigned index) {
    if (!g_multi_base) return;
    for (unsigned i = 0; i < kMaxVoices; ++i) {
        auto& group = g_multi.groups[i];
        for (unsigned ch = 0; ch < group.count; ++ch) {
            if (group.slots[ch] != index+1) continue;
            group.slots[ch] = 0;
            const auto handle = g_multi_base + i*kMultiSize;
            st32(handle + 8 + ch*4, 0);
            for (auto id : group.slots) if (id) return;
            group = {};
            std::memset(mem::ptr(handle), 0, kMultiSize);
            return;
        }
    }
}
