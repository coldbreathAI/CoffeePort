// Runtime modules are registered once per first acquire and removed on
// last release. Snapshot subscribers under the loader lock, then drop it
// before invoking guest code. A callback may call the loader recursively.
namespace cafe_notifications {
using Listener = std::pair<uint32_t, uint32_t>;
static std::vector<Listener> subscribers;
static void deliver(Cpu* c, const std::vector<Listener>& listeners, uint32_t h,
                    const std::string& module, bool loaded) {
    if (listeners.empty()) return;
    uint32_t bottom = 0, top = 0;
    if (module.size() > 255 || !threads::current_stack_bounds(c, bottom, top) ||
        uint64_t(bottom) + 0x200 > c->r[1] || !cafe_sync::mapped(c->r[1] - 0x200, 0x200)) return;
    struct Frame {
        Cpu* cpu;
        uint32_t sp;
        ~Frame() { cpu->r[1] = sp; }
    } frame{c, c->r[1]};
    c->r[1] -= 0x180;
    st32(c->r[1], frame.sp);
    const auto info = c->r[1] + 0x40, name = info + 0x28;
    for (auto it = listeners.rbegin(); it != listeners.rend(); ++it) {
        memset(mem::ptr(info), 0, 0x28);
        st32(info, name);
        memcpy(mem::ptr(name), module.c_str(), module.size() + 1);
        guest_call(c, it->first, {h, it->second, loaded ? 1u : 0u, info});
    }
}
}
HLE(coreinit, OSDynLoad_AddNotifyCallback) {
    const auto fn = arg(c, 0);
    if (!fn || (fn & 3) || !dispatch::lookup(fn)) { ret(c, 0xbad1000e); return; }
    std::lock_guard<std::mutex> hold(g_dyn_mutex);
    cafe_notifications::subscribers.emplace_back(fn, arg(c, 1));
    ret(c, 0);
}
// Both spellings occur in Cafe export tables.
HLE(coreinit, OSDynLoad_AddNofifyCallback) { hle_impl_coreinit_OSDynLoad_AddNotifyCallback(c); }
HLE(coreinit, OSDynLoad_DelNotifyCallback) {
    const auto fn = arg(c, 0);
    if (!fn) { ret(c, 0xbad1000e); return; }
    std::lock_guard<std::mutex> hold(g_dyn_mutex);
    auto& list = cafe_notifications::subscribers;
    auto it = std::find(list.rbegin(), list.rend(), cafe_notifications::Listener{fn, arg(c, 1)});
    if (it != list.rend()) list.erase(it.base() - 1);
    ret(c, 0);
}
HLE(coreinit, OSDynLoad_GetLoaderHeapStatistics) {
    const auto p = arg(c, 0);
    if (!cafe_sync::mapped(p, 0x18)) { ret(c, 0xbad1001e); return; }
    // Static HLE modules take no guest RPL code or data heap.
    memset(mem::ptr(p), 0, 0x18);
    ret(c, 0);
}
HLE(coreinit, OSGetSymbolName) {
    const auto addr = arg(c, 0), p = arg(c, 1), size = arg(c, 2);
    ret(c, addr);
    if (!size || !cafe_sync::mapped(p, size)) return;
    st8(p, 0);
    if (size < 16) return;
    std::string name = "unknown";
    {
        std::lock_guard<std::mutex> hold(g_dyn_mutex);
        for (auto& pair : g_dyn_exports) {
            if (pair.second == addr) { name = pair.first; break; }
        }
    }
    if (name == "unknown") {
        for (unsigned i = 0; i < g_recomp_import_count; ++i) {
            const auto& item = g_recomp_imports[i];
            if (item.addr != addr) continue;
            name = std::string(item.lib) + "." + item.name;
            break;
        }
    }
    const auto n = std::min<size_t>(size - 1, name.size());
    memcpy(mem::ptr(p), name.data(), n);
    st8(p + uint32_t(n), 0);
}
