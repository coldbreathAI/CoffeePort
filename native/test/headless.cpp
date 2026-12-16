#include "gfx/renderer.h"
/* Linux-only harness for the translated guest entry. Never included in the NRO. */
#include "runtime.h"
#include "input.h"
#include "overlay/text_entry.h"
#include <signal.h>
#include <execinfo.h>
#include <unistd.h>
#include <cstring>
#include <cstdlib>
namespace audio { void init(){} void flush(){} int channels(){return 2;} void push(const short*,int){} int buffered_frames(){return 4800;} int target_frames(){return 4800;} void stats(uint64_t&a,uint64_t&b){a=b=0;} bool gamepad_sounds(){return false;} float gamepad_sounds_volume(){return 0;} }
#include <cstdio>
#ifdef COFFEE_ROUTE_TEST
#include <atomic>
#include <string_view>
static std::atomic<bool> quiet{false};
bool coffee_test_watched(const std::string& path) {
    static const char* target=std::getenv("COFFEE_TEST_WATCH");
    if (!target || !*target) return false;
    std::string_view suffix(target);
    return path.size()>suffix.size() && path[path.size()-suffix.size()-1]=='/' &&
        std::string_view(path).ends_with(suffix);
}
void coffee_test_range(int64_t start, size_t count) {
    if (start<0 || !count) return;
    if (!quiet.exchange(true))
        std::fprintf(stderr,"[test-input] released at swap %llu\n",
                     (unsigned long long)render::frame_count());
    std::fprintf(stderr,"[test-range] %lld %zu\n",(long long)start,count);
}
#endif
namespace input {
bool pro_controller(){return false;}
PadState read() {
    PadState p{};
#ifdef COFFEE_ROUTE_TEST
    if(quiet.load()) return p;
#endif
    const auto f=render::frame_count();
    static const char* script=std::getenv("COFFEE_TEST_BUTTONS");
    if (!script || !*script) {
        if(f>250 && (f%52)<6) p.buttons=kA;
        if(f==2160 || f==2161) p.buttons=kPlus;
        return p;
    }
    static const auto frames=[](const char* key,unsigned fallback){
        const auto* raw=std::getenv(key);
        return raw && *raw ? std::strtoul(raw,nullptr,10) : fallback;
    };
    static const auto start=frames("COFFEE_TEST_FIRST",260);
    static const auto interval=frames("COFFEE_TEST_STEP",52);
    static const auto duration=frames("COFFEE_TEST_HOLD",6);
    static const auto stop=frames("COFFEE_TEST_STOP",0);
    if (!interval || f<start || (stop && f>=stop) || (f-start)%interval>=duration) return p;
    switch(script[((f-start)/interval)%std::strlen(script)]) {
        case 'A': p.buttons=kA;break;
        case 'B': p.buttons=kB;break;
        case 'X': p.buttons=kX;break;
        case 'Y': p.buttons=kY;break;
        case '+': p.buttons=kPlus;break;
        case '-': p.buttons=kMinus;break;
        case 'D': p.buttons=kDown;p.ly=-1;break;
        case 'U': p.buttons=kUp;p.ly=1;break;
        case 'L': p.buttons=kLeft;p.lx=-1;break;
        case 'R': p.buttons=kRight;p.lx=1;break;
    }
    return p;
}
void prompt_text(const std::u16string&,int,std::function<void(bool,std::u16string)> f){f(false,{});}
}
#ifdef COFFEE_ROUTE_TEST
// Host only. A successful read or save is stronger evidence than an open.
// Keep one record per handle, even for streamed audio with tiny packets.
void coffee_test_io(const char* type, const std::string& path, size_t bytes) {
    if(path.find_first_of("\r\n")!=std::string::npos) return;
    std::fprintf(stderr,"[test-io] %llu %s %zu %s\n",
        (unsigned long long)render::frame_count(),type,bytes,path.c_str());
}
#endif
namespace text_entry { bool start(const Request&,Done){return false;} void dismiss(){} }
#ifdef NEXO_GENERIC
#include "vpad_state.h"
unsigned coffee_vpad::consume(Sample* dest,unsigned count) {
    std::lock_guard guard(mutex);
    return state.read(dest,count,input::read());
}
#endif
namespace fixed_seed {bool enabled(){return false;}}
namespace rumble {void gamepad_pattern(unsigned,const unsigned char*,unsigned){} void gamepad_stop(unsigned){} void pro_motor(unsigned,bool){} }
namespace mods {bool fast_forward(){return false;}}
namespace interp {uint64_t logic_steps(){return 0;} const char* phase_name(){return "test";}}
namespace perf_hint {void add_current_thread(){}}
namespace thread_sampler {void add_current_thread(const char*){}}
static thread_local unsigned recent[64];
static thread_local int pos;
extern "C" {int g_ppc_trace=1; void ppc_trace_enter(uint32_t addr){recent[pos++&63]=addr;}}
static void crash(int sig,siginfo_t* i,void* context){
    fprintf(stderr,"test-stop %d at %p\n",sig,i->si_addr);
    for(int n=0;n<64;++n)fprintf(stderr,"%08X%c",recent[(pos+n)&63],n%8==7?'\n':' ');
    void* a[30]; int count=backtrace(a,30);backtrace_symbols_fd(a,count,2);_exit(100+sig);
}
__attribute__((constructor)) static void register_signal(){
    struct sigaction action{}; action.sa_sigaction=crash; action.sa_flags=SA_SIGINFO;
    for(int sig : {SIGSEGV,SIGBUS,SIGABRT,SIGILL,SIGFPE})sigaction(sig,&action,nullptr);
}
