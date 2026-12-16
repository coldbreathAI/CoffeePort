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
namespace input { bool pro_controller(){return false;} PadState read(){PadState p{};auto f=render::frame_count(); if(f>250 && (f%52)<6)p.buttons=kA; if(f>1760 && (f%500)<80) {p.buttons|=kRight; p.lx=1.0f;} if(f>3200)p.buttons|=kY;return p;} void prompt_text(const std::u16string&,int,std::function<void(bool,std::u16string)> f){f(false,{});} }
namespace text_entry { bool start(const Request&,Done){return false;} void dismiss(){} }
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
