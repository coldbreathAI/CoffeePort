// SwitchWakerHD (this fork): the Switch parts of main.cpp, called from its marked hooks (main_switch.h):
// the CPU exception handler and crash report, the session logs, settings.ini read before the static
// initialisers, and the console's start-up steps.
#include "main_switch.h"
#include "../nexo_profile.h"
#include "../coffee_game_dir.h"

#include <switch.h>

#include "debug_switch.h"
#include "startup_checks_switch.h"
#include "prepare_graphics_switch.h"
#include "overlay_switch.h"
#include "background_shaders_switch.h"
#include "settings_ini.h"
#include "settings_switch.h"
#include "update_notice_switch.h"
#include "saltynx_switch.h"
#include <sys/stat.h>
#include <dirent.h>
#include <cerrno>
#include <ctime>
#include <algorithm>
#include <cstdlib>
#include <exception>
#include <vector>
#include <atomic>
#include <unistd.h>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>

#include "../gx2/gx2.h"
#include "../mods/manager.h"
#include "recomp_table.h"
#include "../runtime.h"
#include "host.h"
#include "switch_toolchain.h"

// CPU exceptions (a bad memory access, a jump to a bad address, abort's trap): the kernel sends them
// to the process's entry point, which is hbloader's; hbloader passes them to the NRO's entry point
// (nx-hbloader trampoline.s), and libnx's crt0 calls __libnx_exception_handler on the stack below.
// It writes into the session log (logs/coffeeport_<date>_<time>.log) the log lines still waiting for the writer thread,
// what crashed and where, the registers, and the return addresses found on the stack. Code
// addresses are given as code+offset: `addr2line -f -C -e <ELF> 0x<offset>` names
// the function (the ELF of the same build). When the handler returns, libnx raises svcBreak and
// Atmosphere writes its crash report as before.
void log_crash_write(const char* text, size_t n);  // core.cpp
extern "C" {
alignas(16) u8 __nx_exception_stack[0x10000];
u64 __nx_exception_stack_size = sizeof(__nx_exception_stack);
extern char* fake_heap_end;  // libnx: the heap malloc grows into (sbrk)
void __libnx_exception_handler(ThreadExceptionDump* ctx);
}
namespace render {
uint64_t frame_count();
void register_deko3d();  // gfx/deko/backend.cpp
}
// what crashed and where, into the logs (CPU exception handler, abort): kind, pc/lr/sp/fp, the fault
// address, the registers when known, the frame-pointer chain and the code addresses on the stack
static void crash_report(const char* kind, uint64_t pc, uint64_t lr, uint64_t sp, uint64_t fp, uint64_t far,
                         const ThreadExceptionDump* ctx, bool terminated = false) {
    static std::atomic<int> entered{0};
    if (entered.fetch_add(1)) return;  // a second thread crashing meanwhile: the first one reports
    static char buf[16384];
    size_t n = 0;
    auto put = [&](const char* fmt, auto... a) {
        if (n >= sizeof buf - 1) return;
        int w;
        if constexpr (sizeof...(a) == 0) w = snprintf(buf + n, sizeof buf - n, "%s", fmt);
        else w = snprintf(buf + n, sizeof buf - n, fmt, a...);
        if (w > 0) n = std::min(sizeof buf - 1, n + size_t(w));
    };
    const uint64_t base = host::executable_base();
    uint64_t textEnd = base;
    {
        MemoryInfo mi{};
        u32 page = 0;
        if (R_SUCCEEDED(svcQueryMemory(&mi, &page, base)) && mi.size <= UINT64_MAX - mi.addr)
            textEnd = mi.addr + mi.size;
    }
    char names[3][40];
    auto where = [&](int slot, uint64_t a) -> const char* {
        if (a >= base && a < textEnd) snprintf(names[slot], sizeof names[slot], "code+0x%llx", (unsigned long long)(a - base));
        else snprintf(names[slot], sizeof names[slot], "0x%llx", (unsigned long long)a);
        return names[slot];
    };
    if (terminated) put("\nFATAL: std::terminate\n");
    put("\n[crash] %s in thread \"%.128s\", frame %llu\n", kind, host::thread_label.c_str(),
        (unsigned long long)render::frame_count());
    put("[crash] pc %s, lr %s, sp 0x%llx, fault address 0x%llx\n", where(0, pc), where(1, lr), (unsigned long long)sp,
        (unsigned long long)far);
    const char* stage = gx2::g_render_stage.load(std::memory_order_relaxed);
    put("[crash] render thread: %.128s\n", stage ? stage : "waiting");
    // Persist the cause before touching thread state or walking a possibly
    // damaged stack. The crash writer tries the log lock only once.
    log_crash_write(buf, n);
    n = 0;
    if (Cpu* c = threads::current())
        put("[crash] guest thread %08x: lr %08x, r1 %08x, r3 %08x, r4 %08x\n", threads::current_thread(), c->lr, c->r[1],
            c->r[3], c->r[4]);
    if (ctx) {
        for (int i = 0; i < 29; i += 4) {
            put("[crash]");
            for (int j = i; j < i + 4 && j < 29; j++) put(" x%d %llx", j, (unsigned long long)ctx->cpu_gprs[j].x);
            put("\n");
        }
    }
    put("[crash] fp %llx\n", (unsigned long long)fp);
    // the stack the thread was on: frame-pointer chain, then every word that is a code address
    MemoryInfo st{};
    u32 page = 0;
    if (sp && !(sp & 7) && R_SUCCEEDED(svcQueryMemory(&st, &page, sp)) && (st.perm & Perm_R)
        && st.size <= UINT64_MAX - st.addr && sp >= st.addr && sp < st.addr + st.size) {
        const uint64_t lo = sp, hi = st.addr + st.size;
        put("[crash] frames:");
        for (int i = 0; i < 32 && fp >= lo && fp <= hi && hi - fp >= 16 && !(fp & 7); i++) {
            const uint64_t* f = reinterpret_cast<const uint64_t*>(fp);
            put(" %s", where(2, f[1]));
            if (f[0] <= fp) break;
            fp = f[0];
        }
        put("\n[crash] code addresses on the stack:");
        int found = 0;
        const uint64_t end = lo + std::min<uint64_t>(0x10000, hi - lo);
        for (uint64_t a = lo; end - a >= 8 && found < 48; a += 8) {
            const uint64_t v = *reinterpret_cast<const uint64_t*>(a);
            if (v >= base && v < textEnd) {
                put(" %s", where(2, v));
                found++;
            }
        }
        put("\n");
    }
    char* top = static_cast<char*>(sbrk(0));
    if (fake_heap_end && top && top != reinterpret_cast<char*>(-1))
        put("[crash] heap never used: %llu MiB\n", (unsigned long long)((fake_heap_end - top) >> 20));
    put("[crash] build %s %s; symbols: addr2line -f -C -e <ELF> <offset> with the ELF of this build\n", __DATE__, __TIME__);
    put("[crash] toolchain: %s\n", switch_toolchain::info());
    // Best-effort appendix only. Do not drain the queue or sync the SD again.
    if (const int fd = fileno(stderr); fd >= 0) (void)!write(fd, buf, n);
}
void __libnx_exception_handler(ThreadExceptionDump* ctx) {
    const uint32_t ec = ctx->esr >> 26;
    const char* what = ec == 0x24 || ec == 0x25 ? "data abort (bad memory access)"
                       : ec == 0x20 || ec == 0x21 ? "instruction abort (jump to a bad address)"
                       : ec == 0x22 ? "misaligned pc" : ec == 0x26 ? "misaligned stack pointer"
                       : ec == 0x3C ? "breakpoint (a trap instruction)"
                       : ec == 0x00 ? "undefined instruction" : "other";
    char kind[128];
    snprintf(kind, sizeof kind, "CPU exception: %s (desc 0x%x, esr 0x%08x)", what, ctx->error_desc, ctx->esr);
    crash_report(kind, ctx->pc.x, ctx->lr.x, ctx->sp.x, ctx->fp.x, ctx->far.x, ctx);
}
// abort() from anywhere in the NRO (Mesa included: -Wl,--wrap=abort) raises svcBreak, which the exception
// handler does not see: the caller goes into the log first
extern "C" void __real_abort(void);
extern "C" void __wrap_abort(void) {
    crash_report("abort() called", reinterpret_cast<uint64_t>(__builtin_return_address(0)), 0,
                 reinterpret_cast<uint64_t>(__builtin_frame_address(0)), reinterpret_cast<uint64_t>(__builtin_frame_address(0)),
                 0, nullptr);
    __real_abort();
    for (;;) {}
}
// The terminating thread might own the log or stdio lock. Avoid log_flush,
// formatted stderr output and arbitrary exception text on this path.
void main_switch::install_crash_handler() {
    std::set_terminate([] {
        const auto frame = reinterpret_cast<uint64_t>(__builtin_frame_address(0));
        crash_report("abort() called", reinterpret_cast<uint64_t>(__builtin_return_address(0)), 0,
                     frame, frame, 0, nullptr, true);
        abort();
    });
}
// Session logs: each session writes only logs/coffeeport_<date>_<time>.log (the console clock at startup), so
// the newest file in logs/ is always the current session. logs/ keeps the kMaxSessionLogs most recent
// session logs, the current one included; older ones are deleted by age (modification time, then name).
// Preserve a fallback log and same-second restarts as separate sessions.
static void start_session_logs(const struct tm& t, char* name, size_t size) {
    constexpr size_t kMaxSessionLogs = 10;
    mkdir("logs", 0777);
    auto session_file = [](const char* file) {
        if (strncmp(file, "coffeeport_", 11) != 0) return false;
        const char* p = file + 11;
        for (const char c : std::string_view("dddd-dd-dd_dd-dd-dd")) {
            if (c == 'd' ? (*p < '0' || *p > '9') : *p != c) return false;
            ++p;
        }
        if (*p == '_' && strspn(p + 1, "0123456789") == 6) p += 7;
        return strcmp(p, ".log") == 0;
    };
    struct Log {
        std::string path;
        time_t mtime;
    };
    std::vector<Log> logs;
    if (DIR* dir = opendir("logs")) {
        while (dirent* e = readdir(dir)) {
            if (!session_file(e->d_name)) continue;
            const std::string path = std::string("logs/") + e->d_name;
            struct stat st;
            if (stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode))
                logs.push_back({path, st.st_mtime});
        }
        closedir(dir);
    }
    auto available = [&](const struct tm& stamp, char* out, size_t capacity) {
        char stem[64];
        const int length = snprintf(stem, sizeof stem, "logs/coffeeport_%04d-%02d-%02d_%02d-%02d-%02d",
                                    stamp.tm_year + 1900, stamp.tm_mon + 1, stamp.tm_mday,
                                    stamp.tm_hour, stamp.tm_min, stamp.tm_sec);
        if (length < 0 || size_t(length) >= sizeof stem) return false;
        // Keep the names ordered even when an older suffix was rotated out
        // and the SD timestamp still has not advanced.
        int next = 0;
        for (const auto& log : logs) {
            if (log.path.compare(0, length, stem) != 0) continue;
            const char* tail = log.path.c_str() + length;
            next = std::max(next, *tail == '_' ? atoi(tail + 1) + 1 : 1);
        }
        if (next > 999999) return false;
        const int len = next ? snprintf(out, capacity, "%s_%06d.log", stem, next)
                             : snprintf(out, capacity, "%s.log", stem);
        if (len < 0 || size_t(len) >= capacity) return false;
        struct stat st{};
        return stat(out, &st) != 0 && errno == ENOENT;
    };
    struct stat fallback{};
    if (stat("coffeeport.log", &fallback) == 0 && S_ISREG(fallback.st_mode)) {
        struct tm stamp{};
        localtime_r(&fallback.st_mtime, &stamp);
        char old[96];
        if (available(stamp, old, sizeof old) && rename("coffeeport.log", old) == 0)
            logs.push_back({old, fallback.st_mtime});
    }
    if (!available(t, name, size)) {
        name[0] = 0;
        return;
    }
    std::sort(logs.begin(), logs.end(), [](const Log& a, const Log& b) {
        return a.mtime != b.mtime ? a.mtime < b.mtime : a.path < b.path;
    });
    for (size_t i = 0; i + kMaxSessionLogs <= logs.size(); i++) remove(logs[i].path.c_str());
}

#ifdef NEXO_GENERIC
#include "../automatic.h"
#endif
void main_switch::start(){
#ifdef NEXO_GENERIC
    const char* base=nexo_base_path;
    if(!coffee_game_dir::matches(base))
        fatal("CoffeePort: directorio de juego no valido");
#else
    constexpr const char* base="sdmc:/switch/CoffeePort/games/New Super Mario Bros. U + New Super Luigi U";
    static_assert(coffee_game_dir::matches(base));
#endif
    // Both direct and launcher starts enter the existing installation. Never
    // create a second game directory or switch to a different copy's saves.
    if(chdir(base)!=0) fatal("No se pudo acceder a %s",base);
    render::register_deko3d();
    const time_t now=time(nullptr);
    struct tm t{}; localtime_r(&now,&t);
    char path[128];start_session_logs(t,path,sizeof path);
    if(!path[0] || !freopen(path,"a",stderr)) freopen("coffeeport.log","a",stderr);
    setvbuf(stderr,nullptr,_IOLBF,0);
    struct stat saved{};
    if(stat("save",&saved)==0 ? !S_ISDIR(saved.st_mode) : mkdir("save",0777)!=0)
        fatal("No se pudo acceder a %s/save",base);
    host::place_thread(0);
#ifdef NEXO_GENERIC
    LOG("[coffeeport] %s, CoffeePort " NEXO_AUTOMATIC_RELEASE ", build %s %s, CP_RETURN_V1, CP_SHORT_EXIT", nexo_edition, __DATE__,__TIME__);
#else
    LOG("[coffeeport] New Super Mario Bros. U + New Super Luigi U EUR v0, CoffeePort " NEXO_PORT_VERSION ", build %s %s",__DATE__,__TIME__);
#endif
    LOG("[coffeeport] imagen %p", (void*)host::executable_base());
#ifdef NEXO_GENERIC
    log_flush();  // Keep the build identity even on an early startup failure.
#endif
}
