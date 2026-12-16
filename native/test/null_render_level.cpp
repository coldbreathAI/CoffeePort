// Linux test only. Count submissions and swaps, never synthesize an image.
#include "gfx/renderer.h"
#include <atomic>
#include <cstdio>
#include <unistd.h>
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
        uint64_t f=++swaps;
        if(f<4||f%60==0) fprintf(stderr,"GX2 swaps=%lu draws=%lu TV=%lu DRC=%lu\n",f,draws.load(),tv.load(),drc.load());
        if(f==5400)_exit(draws>0?0:72);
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
