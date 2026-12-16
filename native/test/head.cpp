// SPDX-License-Identifier: MPL-2.0
// Linux CPU smoke test. Saves live in the test directory.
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

int main(int argc, char** argv) {
    config::game_dir="game";config::save_dir="save";
#ifdef NEXO_GENERIC
    if (argc != 2 || std::filesystem::path(argv[1]).filename() != argv[1]) return 2;
    const char* rpx = argv[1];
#else
    const char* rpx = "red-pro2.rpx";
#endif
    const std::string file = config::game_dir+"/code/"+rpx;
    if(!std::filesystem::is_regular_file(file)||!std::filesystem::is_directory(config::game_dir+"/content"))
        fatal("Missing game/code/%s or game/content",rpx);
    if(mods::hash::sha256_file(file)!=g_guest_build_rpx_sha256)
        fatal("RPX does not match the translated code");

    LOG("[nexo] reservando memoria");
    mem::init();
    static LoadedModule mod{};
    if(!load_rpx(file,mod)||mod.entry!=g_recomp_entry_point) fatal("Nexo: error al cargar RPX");
    LOG("[nexo] entrada %08X sda %08X sda2 %08X fin %08X",mod.entry,mod.sda_base,mod.sda2_base,mod.data_end);
    dispatch::init();
    init_data_imports();
    mem_setup_heaps(mod.data_end);
    threads::init(mod);
    static uint32_t args=mem::runtime_alloc(16);
    auto length=uint32_t(std::strlen(rpx)+1);
    auto name=mem::runtime_alloc(length);
    mem::write_cstr(name,rpx,length);
    st32(args,name); st32(args+4,0);

    threads::run_main(mod,1,args);
    return 0;
}
