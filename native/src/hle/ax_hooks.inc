// SPDX-License-Identifier: MPL-2.0
// snd_user and snduser2 expose the same pair of guest function pointers.
// AXFXGetHooks callers may invoke the returned defaults directly. The delay
// lines used by the host renderer remain host-owned, outside the Cafe heap.
#include <mutex>
uint32_t mem_default_alloc(uint32_t size, int32_t align);
void mem_default_free(uint32_t p);

namespace {
namespace ax_hooks {
void allocate(Cpu* c) {
    ret(c, mem_default_alloc(arg(c, 0), 0x40));
}
void release(Cpu* c) {
    if (uint32_t p = arg(c, 0)) mem_default_free(p);
}
struct Pair {
    uint32_t alloc = dispatch::register_host(allocate, "AXFXDefaultAlloc");
    uint32_t free = dispatch::register_host(release, "AXFXDefaultFree");
};
Pair& current() {
    static Pair callbacks;
    return callbacks;
}
std::mutex mutex;
} // namespace ax_hooks
} // namespace

HLE(snd_user, AXFXGetHooks) {
    const auto alloc = arg(c, 0), free = arg(c, 1);
    if ((alloc && !ax_legacy::buffer(alloc, 4)) ||
        (free && !ax_legacy::buffer(free, 4))) return;
    std::lock_guard<std::mutex> lock(ax_hooks::mutex);
    const auto& callbacks = ax_hooks::current();
    if (alloc) st32(alloc, callbacks.alloc);
    if (free) st32(free, callbacks.free);
}

HLE(snd_user, AXFXSetHooks) {
    std::lock_guard<std::mutex> lock(ax_hooks::mutex);
    ax_hooks::current() = {arg(c, 0), arg(c, 1)};
}
