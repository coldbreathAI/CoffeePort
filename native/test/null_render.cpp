// Linux test only. Count submissions and swaps, never synthesize an image.
#include "gfx/renderer.h"
#include <atomic>
#include <cinttypes>
#include <cstdio>
#include <unistd.h>
#ifndef NEXO_TEST_SWAPS
#define NEXO_TEST_SWAPS 10800
#endif
namespace render {
static std::atomic<uint64_t> swaps{0}, draws{0}, tv{0}, drc{0};
uint64_t frame_count(){return swaps.load();}
Api active(){return Api::Platform;}
const char* api_name(Api){return "CPU submission test";}
static Backend dummy(){
    Backend b{};
    b.api=Api::Platform;
    b.draw=[](auto...){++draws;};
    b.clear_color=[](auto...){};
    b.clear_depth_stencil=[](auto...){};
    b.copy_surface=[](auto...){};
    b.copy_to_scan=[](uint32_t,uint32_t target){if(target==1)++tv;else ++drc;};
    b.swap=[](){
        // Only the render thread runs this callback. Sample every swap,
        // including blank frames, before thinning the human-readable log.
        static uint64_t previous=0, first=0, last=0, changes=0, run=0, longest=0;
        const uint64_t f=++swaps, total=draws.load(), count=total-previous;
        previous=total;
        if(f==1) first=count;
        else if(count!=last) { ++changes; run=0; }
        last=count;
        if(++run>longest) longest=run;
        if(f<4 || f%60==0 || f==NEXO_TEST_SWAPS)
            fprintf(stderr, "GX2 swaps=%" PRIu64 " draws=%" PRIu64 " TV=%" PRIu64 " DRC=%" PRIu64
                    " first=%" PRIu64 " last=%" PRIu64 " changes=%" PRIu64 " longest=%" PRIu64 "\n",
                    f,total,tv.load(),drc.load(),first,last,changes,longest);
        if(f==NEXO_TEST_SWAPS) {
            fflush(stderr);
            _exit(total>0?0:72);
        }
    };
    b.peek_z=[](auto...){};
    b.peek_retire=[](){};
    b.set_frame_aspect=[](float){};
    b.target_aspect_factors=[](uint32_t,uint32_t,float& x,float& y){x=y=1;return false;};
    b.frames_completed=frame_count;
    b.with_autorelease_pool=[](void(*fn)()){fn();};
    b.set_tv_format=[](auto...){};
    b.invalidate=[](auto...){};
    b.guest_flush=[](){};
    b.wait_idle=[](){};
    b.write_back=[](){};
    b.ss_reset=[](){};
    b.frame_count=frame_count;
    b.request_tv_dump=[](const std::string&,int){};
    b.request_capture=[](){};
    b.shutdown=[](){};
    b.res_scale=[](){return 1.f;};
    b.device=[](){return std::string("test");};
    return b;
}
static const Backend null_renderer=dummy();
const Backend* g_backend=&null_renderer;
}
