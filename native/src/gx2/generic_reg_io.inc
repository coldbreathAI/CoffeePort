// Guest GX2 register blocks. Layout checked against wut gx2/registers.h;
// Latte fields are in hardware bit order. All memory access is big endian.
// Fixed-function setters enqueue commands; no render-thread register reads.
#include <bit>
#include <algorithm>
#include <cstdint>
#include <cmath>

// Latte PA_SC_AA_CONFIG. Preserve the guest sample count in display lists.
// The current renderer resolves to a single-sample color attachment.
HLE(gx2, GX2SetAAMode) {
    const uint32_t samples=arg(c,0);
    if(samples<=3) gx2::set_reg(0xa301,samples);
}
// A GX2HiStencilInfoReg contains two twelve-byte descriptors followed by
// two encoded DB_SRESULTS_COMPARE_STATE words. Never dereference a partial block.
HLE(gx2, GX2SetHiStencilInfo) {
    const auto p=arg(c,0);
    if((p&3) || !cafe_sync::mapped(p,32)) return;
    gx2::set_reg(0xa34a,ld32(p+24));
    gx2::set_reg(0xa34b,ld32(p+28));
}
HLE(gx2, GX2SetSpecialState) {
    // Clear uses pre-transformed positions and DX depth. Copy has no
    // register writes. Preserve the guest state for other unhandled modes.
    if(arg(c,0)!=0) return;
    const bool clear=arg(c,1)!=0;
    gx2::set_reg(0xa206,clear?0x300u:0x43fu); // PA_CL_VTE_CNTL
    gx2::set_reg(0xa204,clear?0x90000u:0x1000000u); // PA_CL_CLIP_CNTL
}

namespace coffee_regs {
using U = uint32_t;
inline U word(Cpu* c, unsigned i) {
    if (i<8) return arg(c,i);
    const uint64_t slot=uint64_t(c->r[1])+8+4*(i-8);
    return slot<=UINT32_MAX && cafe_sync::mapped(U(slot),4) ? ld32(U(slot)) : 0;
}
inline bool block(U ptr,unsigned n) {
    return !(ptr&3) && cafe_sync::mapped(ptr,n*4);
}
inline float fp(Cpu* c,int i){return float(c->f[i+1].ps0);}
inline U bits(float x){return std::bit_cast<U>(x);}
inline float real(U x){return std::bit_cast<float>(x);}
inline U fixed(float x){return x>0 ? U(std::min(65535.f,x*8.f)) : 0;}
inline void out(Cpu* c,unsigned i,U value,bool byte=false){
    U a=word(c,i);
    if(byte){if(cafe_sync::mapped(a,1))st8(a,uint8_t(value));}
    else if(block(a,1))st32(a,value);
}
inline void putf(Cpu* c,int i,float value){out(c,i,bits(value));}
inline void issue(U base,U count,U byteAddress){
    if (!block(base,count))return;
    for(U i=0;i<count;++i) gx2::set_reg(byteAddress/4+i,ld32(base+4*i));
}
struct Field {unsigned shift,width; bool byte=false;};
template<unsigned N>
static U encode(Cpu* c,const Field (&fields)[N],unsigned first=1){
    U v=0;
    for(unsigned i=0;i<N;++i){
        const auto f=fields[i];
        U a=word(c,first+i);
        const U mask=(1u<<f.width)-1;
        v |= ((f.width==1?U(a!=0):a)&mask)<<f.shift;
    }
    return v;
}
template<unsigned N>
static void decode(Cpu* c,U value,const Field (&fields)[N],unsigned first=1){
    for(unsigned i=0;i<N;++i){
        const auto f=fields[i];
        out(c,first+i,(value>>f.shift)&((1u<<f.width)-1),f.byte);
    }
}
constexpr Field aa[]={{0,8,true},{8,8,true},{16,8,true},{24,8,true}};
constexpr Field blend[]={{0,5},{8,5},{5,3},{29,1},{16,5},{24,5},{21,3}};
constexpr Field color[]={{16,8},{8,8,true},{1,1}};
constexpr Field depth[]={{1,1},{2,1},{4,3},{0,1},{7,1},{8,3},{14,3},{17,3},{11,3},
                          {20,3},{26,3},{29,3},{23,3}};
constexpr Field poly[]={{2,1},{0,1},{1,1},{3,2},{5,3},{8,3},{11,1},{12,1},{13,1}};
constexpr Field stencil[]={{8,8,true},{16,8,true},{0,8,true}};
constexpr Field channels[]={{0,4},{4,4},{8,4},{12,4},{16,4},{20,4},{24,4},{28,4}};
constexpr U offsets[]={0xaa,0x78,0xc6,0x2d,0x93};
inline float guard(float start,float size){
    if(size<0){start+=size;size=-size;}
    float space=start+8192.f;
    if(space<=0)space=8192.f-(size+start);
    return 1.f+2.f*space/size;
}
} // namespace coffee_regs

HLE(gx2, GX2SetAAMask) { gx2::set_reg(0x28c48/4,coffee_regs::encode(c,coffee_regs::aa,0)); }

HLE(gx2, GX2InitAAMaskReg) {
    using namespace coffee_regs;
    const U p=word(c,0);
    if(!block(p,1))return;
    st32(p,encode(c,aa));
}

HLE(gx2, GX2GetAAMaskReg) {
    using namespace coffee_regs;
    const U p=word(c,0);
    if(!block(p,1))return;
    const U v=ld32(p);
    decode(c,v,aa);
}

HLE(gx2, GX2SetAAMaskReg) {
    using namespace coffee_regs;
    const U p=word(c,0);
    if(!block(p,1))return;
    issue(p,1,0x28c48);
}

HLE(gx2, GX2InitAlphaTestReg) {
    using namespace coffee_regs;
    const U p=word(c,0);
    if(!block(p,2))return;
    st32(p,(word(c,1)?8:0)|(word(c,2)&7));st32(p+4,bits(fp(c,0)));
}

HLE(gx2, GX2GetAlphaTestReg) {
    using namespace coffee_regs;
    const U p=word(c,0);
    if(!block(p,2))return;
    const U v=ld32(p);
    const U ref=ld32(p+4); out(c,1,(v>>3)&1);out(c,2,v&7);out(c,3,ref);
}

HLE(gx2, GX2InitAlphaToMaskReg) {
    using namespace coffee_regs;
    const U p=word(c,0);
    if(!block(p,1))return;
    U mode=word(c,2);if(mode<5)st32(p,(offsets[mode]<<8)|U(word(c,1)!=0));
}

HLE(gx2, GX2GetAlphaToMaskReg) {
    using namespace coffee_regs;
    const U p=word(c,0);
    if(!block(p,1))return;
    const U v=ld32(p);
    out(c,1,v&1);for(U n=0;n<5;++n)if(((v>>8)&255)==offsets[n]){out(c,2,n);return;}out(c,2,0);
}

HLE(gx2, GX2SetAlphaToMaskReg) {
    using namespace coffee_regs;
    const U p=word(c,0);
    if(!block(p,1))return;
    issue(p,1,0x28d44);
}

HLE(gx2, GX2InitBlendConstantColorReg) {
    using namespace coffee_regs;
    const U p=word(c,0);
    if(!block(p,4))return;
    for(U i=0;i<4;i++)st32(p+4*i,bits(fp(c,i)));
}

HLE(gx2, GX2GetBlendConstantColorReg) {
    using namespace coffee_regs;
    const U p=word(c,0);
    if(!block(p,4))return;
    const U v=ld32(p);
    const U a[]={v,ld32(p+4),ld32(p+8),ld32(p+12)};for(U i=0;i<4;i++)out(c,i+1,a[i]);
}

HLE(gx2, GX2InitBlendControlReg) {
    using namespace coffee_regs;
    const U p=word(c,0);
    if(!block(p,2))return;
    const U b=encode(c,blend,2);st32(p,word(c,1)&7); st32(p+4,b);
}

HLE(gx2, GX2GetBlendControlReg) {
    using namespace coffee_regs;
    const U p=word(c,0);
    if(!block(p,2))return;
    const U v=ld32(p);
    const U b=ld32(p+4);out(c,1,v&7);decode(c,b,blend,2);
}

HLE(gx2, GX2InitColorControlReg) {
    using namespace coffee_regs;
    const U p=word(c,0);
    if(!block(p,1))return;
    st32(p,encode(c,color)|(word(c,4)?0:16));
}

HLE(gx2, GX2GetColorControlReg) {
    using namespace coffee_regs;
    const U p=word(c,0);
    if(!block(p,1))return;
    const U v=ld32(p);
    decode(c,v,color);out(c,4,U(((v>>4)&7)==0));
}

HLE(gx2, GX2InitDepthStencilControlReg) {
    using namespace coffee_regs;
    const U p=word(c,0);
    if(!block(p,1))return;
    st32(p,encode(c,depth));
}

HLE(gx2, GX2GetDepthStencilControlReg) {
    using namespace coffee_regs;
    const U p=word(c,0);
    if(!block(p,1))return;
    const U v=ld32(p);
    decode(c,v,depth);
}

HLE(gx2, GX2InitLineWidthReg) {
    using namespace coffee_regs;
    const U p=word(c,0);
    if(!block(p,1))return;
    st32(p,fixed(fp(c,0)));
}

HLE(gx2, GX2GetLineWidthReg) {
    using namespace coffee_regs;
    const U p=word(c,0);
    if(!block(p,1))return;
    const U v=ld32(p);
    putf(c,1,(v&65535)/8.f);
}

HLE(gx2, GX2SetLineWidthReg) {
    using namespace coffee_regs;
    const U p=word(c,0);
    if(!block(p,1))return;
    issue(p,1,0x28a08);
}

HLE(gx2, GX2InitPointLimitsReg) {
    using namespace coffee_regs;
    const U p=word(c,0);
    if(!block(p,1))return;
    st32(p,fixed(fp(c,0))|(fixed(fp(c,1))<<16));
}

HLE(gx2, GX2GetPointLimitsReg) {
    using namespace coffee_regs;
    const U p=word(c,0);
    if(!block(p,1))return;
    const U v=ld32(p);
    putf(c,1,(v&65535)/8.f);putf(c,2,(v>>16)/8.f);
}

HLE(gx2, GX2SetPointLimitsReg) {
    using namespace coffee_regs;
    const U p=word(c,0);
    if(!block(p,1))return;
    issue(p,1,0x28a04);
}

HLE(gx2, GX2InitPointSizeReg) {
    using namespace coffee_regs;
    const U p=word(c,0);
    if(!block(p,1))return;
    st32(p,(fixed(fp(c,0))<<16)|fixed(fp(c,1)));
}

HLE(gx2, GX2GetPointSizeReg) {
    using namespace coffee_regs;
    const U p=word(c,0);
    if(!block(p,1))return;
    const U v=ld32(p);
    putf(c,1,(v>>16)/8.f);putf(c,2,(v&65535)/8.f);
}

HLE(gx2, GX2SetPointSizeReg) {
    using namespace coffee_regs;
    const U p=word(c,0);
    if(!block(p,1))return;
    issue(p,1,0x28a00);
}

HLE(gx2, GX2InitPolygonControlReg) {
    using namespace coffee_regs;
    const U p=word(c,0);
    if(!block(p,1))return;
    st32(p,encode(c,poly));
}

HLE(gx2, GX2GetPolygonControlReg) {
    using namespace coffee_regs;
    const U p=word(c,0);
    if(!block(p,1))return;
    const U v=ld32(p);
    decode(c,v,poly);
}

HLE(gx2, GX2InitPolygonOffsetReg) {
    using namespace coffee_regs;
    const U p=word(c,0);
    if(!block(p,5))return;
    st32(p,bits(16.f*fp(c,1)));st32(p+4,bits(fp(c,0)));st32(p+8,bits(16.f*fp(c,3)));st32(p+12,bits(fp(c,2)));st32(p+16,bits(fp(c,4)));
}

HLE(gx2, GX2GetPolygonOffsetReg) {
    using namespace coffee_regs;
    const U p=word(c,0);
    if(!block(p,5))return;
    const U v=ld32(p);
    const U a[]={ld32(p+4),bits(real(v)/16.f),ld32(p+12),bits(real(ld32(p+8))/16.f),ld32(p+16)};for(U i=0;i<5;i++)out(c,i+1,a[i]);
}

HLE(gx2, GX2InitScissorReg) {
    using namespace coffee_regs;
    const U p=word(c,0);
    if(!block(p,2))return;
    const U x=std::min(8192u,word(c,1)), y=std::min(8192u,word(c,2));
    const U right=x+std::min(8192u-x,word(c,3)), bottom=y+std::min(8192u-y,word(c,4));
    st32(p,0x80000000u|(y<<16)|x);st32(p+4,(bottom<<16)|right);
}

HLE(gx2, GX2GetScissorReg) {
    using namespace coffee_regs;
    const U p=word(c,0);
    if(!block(p,2))return;
    const U v=ld32(p);
    const U end=ld32(p+4),x=v&16383,y=(v>>16)&16383;
    const U right=end&16383, bottom=(end>>16)&16383;
    out(c,1,x);out(c,2,y);out(c,3,right>x?right-x:0);out(c,4,bottom>y?bottom-y:0);
}

HLE(gx2, GX2SetScissorReg) {
    using namespace coffee_regs;
    const U p=word(c,0);
    if(!block(p,2))return;
    issue(p,2,0x28240);
}

HLE(gx2, GX2InitStencilMaskReg) {
    using namespace coffee_regs;
    const U p=word(c,0);
    if(!block(p,2))return;
    st32(p,encode(c,stencil));st32(p+4,encode(c,stencil,4));
}

HLE(gx2, GX2GetStencilMaskReg) {
    using namespace coffee_regs;
    const U p=word(c,0);
    if(!block(p,2))return;
    const U v=ld32(p);
    const U b=ld32(p+4);decode(c,v,stencil);decode(c,b,stencil,4);
}

HLE(gx2, GX2SetStencilMaskReg) {
    using namespace coffee_regs;
    const U p=word(c,0);
    if(!block(p,2))return;
    issue(p,2,0x28430);
}

HLE(gx2, GX2InitTargetChannelMasksReg) {
    using namespace coffee_regs;
    const U p=word(c,0);
    if(!block(p,1))return;
    st32(p,encode(c,channels));
}

HLE(gx2, GX2GetTargetChannelMasksReg) {
    using namespace coffee_regs;
    const U p=word(c,0);
    if(!block(p,1))return;
    const U v=ld32(p);
    decode(c,v,channels);
}

HLE(gx2, GX2SetTargetChannelMasksReg) {
    using namespace coffee_regs;
    const U p=word(c,0);
    if(!block(p,1))return;
    issue(p,1,0x28238);
}

HLE(gx2, GX2InitViewportReg) {
    using namespace coffee_regs;
    const U p=word(c,0);
    if(!block(p,12))return;
    const float x=fp(c,0),y=fp(c,1),w=fp(c,2),h=fp(c,3),n=fp(c,4),f=fp(c,5);
    const bool empty=w==0||h==0;
    const float a[]={w/2,x+w/2,-h/2,y+h/2,(f-n)/2,(f+n)/2,
      empty?1.f:guard(y,h),1.f,empty?1.f:guard(x,w),1.f,std::min(n,f),std::max(n,f)};
    for(U i=0;i<12;i++)st32(p+4*i,bits(a[i]));
}

HLE(gx2, GX2GetViewportReg) {
    using namespace coffee_regs;
    const U p=word(c,0);
    if(!block(p,12))return;
    const U v=ld32(p);
    const float sx=real(v),ox=real(ld32(p+4)),sy=real(ld32(p+8)),oy=real(ld32(p+12)),sz=real(ld32(p+16)),oz=real(ld32(p+20));
    const float a[]={ox-sx,oy+sy,2*sx,-2*sy,oz-sz,oz+sz};
    for(U i=0;i<6;i++)putf(c,i+1,a[i]);
}

HLE(gx2, GX2SetViewportReg) {
    using namespace coffee_regs;
    const U p=word(c,0);
    if(!block(p,12))return;
    issue(p,6,0x2843c);issue(p+24,4,0x28c0c);issue(p+40,2,0x282d0);
}
