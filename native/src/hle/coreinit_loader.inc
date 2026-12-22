// Dynamic handles represent runtime modules. They have no guest RPL
// sections, so only their names are populated in OSDynLoad_NotifyData.
extern uint32_t mem_default_alloc(uint32_t, int32_t);
extern void mem_default_free(uint32_t);
namespace cafe_loader {
static uint32_t tls_alloc, tls_free;
static void allocate(Cpu* c) {
    const auto out = arg(c, 2);
    if (!cafe_sync::mapped(out, 4)) { ret(c, 0xbad1001e); return; }
    const auto p = mem_default_alloc(arg(c, 0), int32_t(arg(c, 1)));
    st32(out, p);
    ret(c, p ? 0 : 0xbad10002);
}
static void release(Cpu* c) { if (arg(c, 0)) mem_default_free(arg(c, 0)); }
static void allocator(Cpu* c, bool tls) {
    const auto a = arg(c, 0), f = arg(c, 1);
    if (!cafe_sync::mapped(a, 4) || !cafe_sync::mapped(f, 4)) { ret(c, 0xbad10017); return; }
    static const auto get = dispatch::register_host(allocate, "OSDynLoadDefaultAlloc");
    static const auto put = dispatch::register_host(release, "OSDynLoadDefaultFree");
    std::lock_guard<std::mutex> hold(g_dyn_mutex);
    const auto alloc_fn = tls ? tls_alloc : g_dyn_alloc_fn;
    const auto free_fn = tls ? tls_free : g_dyn_free_fn;
    st32(a, alloc_fn ? alloc_fn : get);
    st32(f, free_fn ? free_fn : put);
    ret(c, 0);
}
}
HLE(coreinit, OSDynLoad_AcquireContainingModule) {
    const auto address=arg(c,0), section=arg(c,1), out=arg(c,2);
    if ((out&3) || !cafe_sync::mapped(out,4)) return ret(c,0xbad10011);
    if (!address) return ret(c,0xbad10027);
    if (section>2) return ret(c,0xbad10028);
    std::string name;
    bool imported=false;
    for (unsigned i=0;i<g_recomp_import_count;++i) {
        const auto& item=g_recomp_imports[i];
        if (item.addr!=address) continue;
        imported=true;
        if (section && section!=(item.is_func?1u:2u)) continue;
        name=item.lib;
        break;
    }
    std::vector<cafe_notifications::Listener> listeners;
    uint32_t handle=0;
    {
        std::lock_guard<std::mutex> hold(g_dyn_mutex);
        if (name.empty()) for (const auto& pair:g_dyn_exports) {
            if (pair.second!=address) continue;
            imported=true;
            if (section!=2) name=pair.first.substr(0,pair.first.find('.'));
            break;
        }
        if (!name.empty()) {
            normalize_module(name);
            handle=0x70000000 | uint32_t(std::hash<std::string>()(name)&0x0fffffff);
            auto [it,created]=g_dyn_modules.emplace(handle,name);
            if (!created && it->second!=name) return ret(c,0xbad10028);
            if (++g_dyn_refs[handle]==1) listeners=cafe_notifications::subscribers;
        }
    }
    // Translated functions have a real dispatch entry. Do not assign arbitrary
    // mapped data or addresses outside this module to the main executable.
    if (!handle && !imported && section!=2 && !(address&3) &&
        address>=0x02000000 && address<nexo_code_end && dispatch::lookup(address)) handle=UINT32_MAX;
    if (!handle) return ret(c,0xbad10028);
    st32(out,handle);
    if (!listeners.empty()) cafe_notifications::deliver(c,listeners,handle,name,true);
    ret(c,0);
}
HLE(coreinit, OSDynLoad_GetAllocator) { cafe_loader::allocator(c, false); }
HLE(coreinit, OSDynLoad_GetTLSAllocator) { cafe_loader::allocator(c, true); }
HLE(coreinit, OSDynLoad_SetTLSAllocator) {
    if (!arg(c, 0) || !arg(c, 1) || ((arg(c, 0) | arg(c, 1)) & 3) ||
        !dispatch::lookup(arg(c, 0)) || !dispatch::lookup(arg(c, 1))) return ret(c, 0xbad10017);
    std::lock_guard<std::mutex> hold(g_dyn_mutex);
    cafe_loader::tls_alloc = arg(c, 0);
    cafe_loader::tls_free = arg(c, 1);
    ret(c, 0);
}
HLE(coreinit, OSDynLoad_IsModuleLoaded) {
    const auto p = arg(c, 0), out = arg(c, 1);
    if (!cafe_sync::mapped(out, 4)) { ret(c, 0xbad10011); return; }
    std::string name;
    while (name.size() < 256 && cafe_sync::mapped(p + uint32_t(name.size()), 1)) {
        const auto ch = ld8(p + uint32_t(name.size()));
        if (!ch) break;
        name.push_back(char(ch));
    }
    if (name.empty() || name.size() == 256 || !cafe_sync::mapped(p + uint32_t(name.size()), 1)) {
        ret(c, 0xbad10010);
        return;
    }
    normalize_module(name);
    std::lock_guard<std::mutex> hold(g_dyn_mutex);
    for (const auto& [h, module] : g_dyn_modules) {
        if (module != name) continue;
        ++g_dyn_refs[h];
        st32(out, h);
        ret(c, 0);
        return;
    }
    st32(out, 0);
    ret(c, 0xfffffffa);
}
HLE(coreinit, OSDynLoad_GetModuleName) {
    const auto h = arg(c, 0), p = arg(c, 1), size = arg(c, 2);
    if (!cafe_sync::mapped(size, 4)) { ret(c, 0xbad1001e); return; }
    std::lock_guard<std::mutex> hold(g_dyn_mutex);
    auto it = g_dyn_modules.find(h);
    if (it == g_dyn_modules.end()) { ret(c, 0xbad10003); return; }
    const auto n = uint32_t(it->second.size() + 1);
    if (ld32(size) < n) { st32(size, n); ret(c, 0xbad1001f); return; }
    if (!cafe_sync::mapped(p, n)) { ret(c, 0xbad1001e); return; }
    memcpy(mem::ptr(p), it->second.c_str(), n);
    ret(c, 0);
}
HLE(coreinit, OSDynLoad_GetNumberOfRPLs) {
    std::lock_guard<std::mutex> hold(g_dyn_mutex);
    ret(c, uint32_t(g_dyn_modules.size()));
}
HLE(coreinit, OSDynLoad_GetRPLInfo) {
    const auto first = arg(c, 0), count = arg(c, 1), out = arg(c, 2);
    std::lock_guard<std::mutex> hold(g_dyn_mutex);
    if (first > g_dyn_modules.size() || count > g_dyn_modules.size() - first ||
        count > UINT32_MAX / 0x28 || !cafe_sync::mapped(out, count * 0x28)) {
        ret(c, 0);
        return;
    }
    std::vector<uint32_t> handles;
    for (auto& pair : g_dyn_modules) handles.push_back(pair.first);
    std::sort(handles.begin(), handles.end());
    static std::unordered_map<std::string, uint32_t> strings;
    for (uint32_t i = 0; i < count; ++i) {
        const auto& module = g_dyn_modules.at(handles[first + i]);
        auto& addr = strings[module];
        const auto n = uint32_t(module.size() + 1);
        if (!addr) addr = mem::runtime_alloc(n, 4);
        memcpy(mem::ptr(addr), module.c_str(), n);
        memset(mem::ptr(out + i * 0x28), 0, 0x28);
        st32(out + i * 0x28, addr);
    }
    ret(c, 1);
}
#include "coreinit_tls.inc"
