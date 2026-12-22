#include "gx2/generic_surfaces.h"
#include "gx2/generic_display.h"
#include "gfx/deko/cpu_surface_copy.h"
#ifndef _WIN32
#include <sys/mman.h>
#endif
#include <cassert>
#include <cstdio>
using namespace gx2::resources;
namespace {
constexpr uint32_t base=mem::kMem2Start, bytes=64u<<20, ptr=base+16, out=base+256;
uint32_t bump=base+4096, frees=0, invalidations=0, tests=0;
using F = Latte::E_GX2SURFFMT;
using T = Latte::E_GX2TILEMODE;
}
void log_msg(const char*, ...) {}
uint32_t guest_call(Cpu*, uint32_t, std::initializer_list<uint32_t>) { assert(false); return 0; }
void gx2::wait_for_buffer_users() { assert(false); }
uint32_t mem_default_alloc(uint32_t size,int32_t align) {
 uint32_t start = ((bump+align-1)/align)*align;
 assert(start+size<=base+bytes); bump=start+size; return start;
}
void mem_default_free(uint32_t p) { assert(p && p>=base+4096 && p<bump); ++frees; }
void gx2::emit(Op op,const uint32_t* data,uint32_t n) {
 assert(op==OP_INVALIDATE && n==3 && data[0]==2 && data[1]>=base+4096 && data[2]>0); ++invalidations;
}

static void test(F format,T tile,uint32_t width,uint32_t height,uint32_t layers,uint32_t levels) {
 auto *s=descriptor(ptr);
 *s = {};
 s->width=width;s->height=height;s->depth=layers;s->numLevels=levels;
 s->dim=layers>1 ? Latte::E_DIM::DIM_2D_ARRAY:Latte::E_DIM::DIM_2D;
 s->format=format;s->tileMode=tile;s->swizzle=0x300u;
 assert(create(ptr,0x3801,false));
 assert(s->imagePtr && !((unsigned)s->imagePtr%uint32_t(s->alignment)));
 assert(s->mipSize && s->mipPtr && !((unsigned)s->mipPtr%uint32_t(s->alignment)));
 assert(region(*s,-1).size==s->mipSize);
 assert(!region(*s,-2).size && !region(*s,levels).size);
 for(uint32_t i=0;i<levels;++i) {
    auto range=region(*s,i);
    assert(range.addr && range.size);
    const uint32_t w=std::max(1u,width>>i), h=std::max(1u,height>>i);
    auto linear=*s;
    linear.tileMode=T::TM_LINEAR_SPECIAL;linear.width=w;linear.height=h;linear.depth=1;
    linear.dim=Latte::E_DIM::DIM_2D;linear.swizzle=0;linear.numLevels=1;
    gx2calc::CalcSurfaceSizeAndAlignment(&linear);
    for(uint32_t layer=0;layer<layers;++layer) {
       std::vector<uint8_t> in(linear.imageSize), test(linear.imageSize);
       for(size_t k=0;k<in.size();++k)in[k]=uint8_t(k*3 + k/13 + i*11 + layer*7);
       assert(gfxdk::cpu_copy::copy_texels(&linear,in.data(),0,0,s,mem::ptr(range.addr),i,layer,w,h));
       for(uint32_t swap=0;swap<4;swap++){
          assert(open_window(ptr,i,layer,swap,out,out+4));
          auto handle=ld32(out), addr=ld32(out+4);
          assert(handle && addr);
          const auto& win=windows.at(handle);
          assert(win.pitch==mip_pitch(ptr,i)*win.bytes);
          const uint32_t mask=swap==1?1:swap==2?3:swap==3?2:0;
          for(uint32_t row=0;row<win.rows;++row) for(uint32_t x=0;x<win.columns*win.bytes;x++) {
             size_t k=row*win.columns*win.bytes+x;
             auto* b=mem::ptr(addr+win.pitch*row+(x^mask));
             assert(*b==in[k]);
             in[k]^=0x7d;*b=in[k];
          }
          assert(close_window(handle));
          assert(!close_window(handle));
          assert(gfxdk::cpu_copy::copy_texels(s,mem::ptr(range.addr),i,layer,&linear,test.data(),0,0,w,h));
          assert(test==in);
          ++tests;
       }
    }
 }
 assert(!open_window(ptr,levels,0,0,out,out+4));
 assert(!mip_pitch(ptr,levels) && !mip_pitch(0,0));
 assert(!ld32(out) && !ld32(out+4));
 assert(!open_window(ptr,0,layers,0,out,out+4));
 const uint32_t original=s->imagePtr,mips=s->mipPtr, count=frees;
 destroy(ptr); assert(frees==count+1);
 assert(create(ptr,0x3801,true,original,mips));
 destroy(ptr);assert(frees==count+1);
 assert(!s->imagePtr && !s->mipPtr);
}
int main() {
#ifdef _WIN32
 void* mapped=VirtualAlloc(mem::ptr(base),bytes,MEM_RESERVE | MEM_COMMIT,PAGE_READWRITE);
#else
 void* mapped=mmap(mem::ptr(base),bytes,PROT_READ|PROT_WRITE,MAP_ANONYMOUS|MAP_PRIVATE|MAP_FIXED_NOREPLACE,-1,0);
#endif
 assert(mapped==mem::ptr(base));
 for(auto tile:{T::TM_LINEAR_ALIGNED,T::TM_1D_TILED_THIN1,T::TM_2D_TILED_THIN1}) {
    for(auto fmt:{F::R8_G8_B8_A8_UNORM,F::R32_G32_B32_A32_FLOAT,F::BC1_UNORM,F::BC3_UNORM}) {
      test(fmt,tile,128,64,1,7); test(fmt,tile,128,64,2,7);
    }
 }
 assert(tests==invalidations && windows.empty() && owned.empty());
 using namespace gx2::display;
 assert(output_exponent(false,1)==1 && output_exponent(true,1)==1);
 assert(set_gamma(false,2.f) && output_exponent(false,1.f)==0.5f && output_exponent(true,1)==1);
 assert(set_gamma(true,0.5f) && output_exponent(true,1.f)==2.f && output_exponent(false,1.f)==0.5f);
 assert(!set_gamma(true,-0.5f) && !set_gamma(true,0.f) && !set_gamma(true,NAN));
 assert(!descriptor(0) && !descriptor(0xffffffff) && !descriptor(base+1));
#ifdef _WIN32
 VirtualFree(mapped,0,MEM_RELEASE);
#else
 munmap(mapped,bytes);
#endif
 printf("%u GX2 windows round-tripped against deko CPU copy, resource lifecycle and separate gamma states OK\n",tests);
}
