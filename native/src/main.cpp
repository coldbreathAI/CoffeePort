// SPDX-License-Identifier: MPL-2.0
// Launch a verified local executable from its own game directory.
#include <algorithm>
#include <thread>
#include <cstring>
#include <filesystem>
#include <vector>
#include "mods/mod_hash.h"
#include "guest_addr.h"
#include "recomp_table.h"
#include "runtime.h"
#include "crash_addr.h"
#include "crash_context.h"
#include "gfx/renderer.h"
#include "platform/main_switch.h"
#include "platform/host.h"
#ifdef NEXO_GENERIC
#include "automatic.h"
#include "coffee_return.h"
#include <atomic>
#include <cstdio>
// Only called by units selected by the linker's exact title, version,
// RPX digest and three store checks. The game already handles disabled
// occlusion internally, including the transition back out of an interior.
extern "C" unsigned coffee_visible_store(unsigned site, unsigned requested) {
    if (site>2) return requested;
    requested &= 0xffu; // PPC stb only stores the low byte.
    static std::atomic_uint seen{0};
    const unsigned bit=1u<<(2*site+unsigned(requested!=0));
    if (!(seen.fetch_or(bit,std::memory_order_relaxed)&bit))
        LOG("[scene] occlusion site=%u requested=%u active=0",site,unsigned(requested!=0));
    return 0;
}
#else
static constexpr char nexo_rpx_name[] = "red-pro2.rpx";
#endif
void mem_setup_heaps(uint32_t);
void mem_init_data_imports(uint32_t,uint32_t,uint32_t);
static void init_data_imports() {
    uint32_t alloc = 0, alloc_ex = 0, free_ = 0;
    for (unsigned i = 0; i < g_recomp_import_count; i++) {
        const RecompImport& im = g_recomp_imports[i];
        if (im.is_func) continue;
        std::string n = im.name;
        if (n == "MEMAllocFromDefaultHeap") alloc = im.addr;
        else if (n == "MEMAllocFromDefaultHeapEx") alloc_ex = im.addr;
        else if (n == "MEMFreeToDefaultHeap") free_ = im.addr;
        else if (n == "__gh_FOPEN_MAX") st32(im.addr, 20);
        else if (n == "environ") st32(im.addr, im.addr + 0x10);  // empty environment list
    }
    mem_init_data_imports(alloc, alloc_ex, free_);
}

static void index_game_functions() {
    std::vector<std::pair<uintptr_t, uint32_t>> v;
    v.reserve(g_recomp_func_count);
    for (unsigned i = 0; i < g_recomp_func_count; i++)
        if (g_recomp_funcs[i].fn) v.push_back({(uintptr_t)g_recomp_funcs[i].fn, g_recomp_funcs[i].addr});
    std::sort(v.begin(), v.end());
    auto* host = new uintptr_t[v.size()];
    auto* guest = new uint32_t[v.size()];
    for (size_t i = 0; i < v.size(); i++) host[i] = v[i].first, guest[i] = v[i].second;
    crash_addr::set_game_functions(host, guest, v.size());
}


int main(int argc,char** argv){
    main_switch::start();
#ifdef NEXO_GENERIC
    coffee_return::init(argc, argv);
#endif
    main_switch::install_crash_handler();
    config::game_dir="game"; config::save_dir="save";
    crash_context::initialize();
    index_game_functions();
    const std::string file = config::game_dir+"/code/"+nexo_rpx_name;
    if(!std::filesystem::is_regular_file(file)||!std::filesystem::is_directory(config::game_dir+"/content"))
        fatal("CoffeePort: falta game/code/%s o game/content",nexo_rpx_name);
    if(mods::hash::sha256_file(file)!=g_guest_build_rpx_sha256)
        fatal("CoffeePort: este RPX no coincide con la compilacion");
    render::choose(argc,argv);
    LOG("[coffeeport] reservando memoria");
    mem::init();
    static LoadedModule mod{};
    if(!load_rpx(file,mod)||mod.entry!=g_recomp_entry_point) fatal("CoffeePort: error al cargar RPX");
    LOG("[coffeeport] entrada %08X sda %08X sda2 %08X fin %08X",mod.entry,mod.sda_base,mod.sda2_base,mod.data_end);
    dispatch::init();
    init_data_imports();
    mem_setup_heaps(mod.data_end);
    threads::init(mod);
    static uint32_t args=mem::runtime_alloc(16);
    auto length=uint32_t(std::strlen(nexo_rpx_name)+1);
    auto name=mem::runtime_alloc(length);
    mem::write_cstr(name,nexo_rpx_name,length);
    st32(args,name); st32(args+4,0);
    LOG("[coffeeport] iniciando GPU");
    render::init();
    std::thread([] {
        LOG("[coffeeport] lanzando titulo");
        threads::run_main(mod,1,args);
#ifdef NEXO_GENERIC
        log_flush();
        std::fprintf(stderr, "[exit] reason=main-return host_code=0\n[coffeeport] fin del hilo principal\n");
        std::fflush(stderr);
#else
        LOG("[coffeeport] fin del hilo principal");
#endif
        std::exit(0);
    }).detach();
    render::run_main_loop();
    return 0;
}
