// SPDX-License-Identifier: MPL-2.0
// Local PPC side of SMD. The two rings belong to the caller. Nothing
// dispatches to a host device or impersonates a connected IOS processor.
// The local peer uses guest offsets into ordinary, contiguous guest RAM.
namespace cafe_smd {
constexpr uint32_t opened = 0x2222, closed = 0x3333;
enum class Op { Init, Vectors, State, Open, Close, Receive, Send, Vector, Spec };

static bool vector_ok(uint32_t p, uint32_t count) {
    if (!count || count > 4 || (p & 3) || !cafe_sync::mapped(p, count*8)) return false;
    for (uint32_t i = 0; i < count; ++i) {
        const auto addr = ld32(p+8*i), size = ld32(p+8*i+4);
        if (size && !cafe_sync::mapped(addr,size)) return false;
    }
    return true;
}
static bool vector_ptr(uint32_t p) {
    return !(p&3) && cafe_sync::mapped(p,0x28) && vector_ok(p+8,ld32(p+4));
}
static uint32_t request(Cpu* c, Op op) {
    std::lock_guard<std::mutex> hold(gate);
    const auto p = arg(c,0), a = arg(c,1), b = arg(c,2), d = arg(c,3);
    const bool init = op == Op::Init;
    if ((p&3) || !writable_buffer(p,0x680)) return init ? 0 : bad;
    const auto n = init ? b : ld32(p+0x38);
    if (!n || n > (UINT32_MAX - 0x680) / 0x200) return init ? 0 : bad;
    const auto bytes = 0x680 + n*0x200;
    if (!writable_buffer(p,bytes)) return init ? 0 : bad;
    const auto end = p+bytes, ctrl = p+0x80, tx = p+0x680, rx = tx+n*0x100;
    const auto peer = ctrl+0x80, local = ctrl+0x340;
    if (init) {
        if (bytes > a || arg(c,4)>2) return 0;
        uint8_t name[16]{};
        for (unsigned i=0; i<16; ++i) {
            if (!cafe_sync::mapped(d+i,1)) return 0;
            if (!(name[i]=ld8(d+i))) break;
            if (i==15) return 0;
        }
        std::memset(mem::ptr(p),0,0x680);
        std::memcpy(mem::ptr(ctrl),name,16);
        st32(p,p); st32(p+4,ctrl); st32(p+8,arg(c,4)); st32(p+0x38,n);
        st32(p+0x3c,tx); st32(p+0x40,rx); st32(p+0x44,1);
        for (auto side : {peer,local}) {
            st32(side,closed); st32(side+0x80,n);
            st32(side+0x200,side==local ? tx : rx);
        }
        return p;
    }
    const auto state = ld32(p+0x44);
    if (ld32(p)!=p || ld32(p+4)!=ctrl || ld32(p+0x3c)!=tx || ld32(p+0x40)!=rx ||
        !state || state>3 || ld32(peer+0x80)!=n || ld32(local+0x80)!=n ||
        ld32(peer+0x200)!=rx || ld32(local+0x200)!=tx) return bad;
    if (op==Op::Vectors) {
        if (!outside(a,0x18,p,end)) return bad;
        st32(a,ctrl); st32(a+4,0x600); st32(a+8,tx); st32(a+12,n*0x100);
        st32(a+16,rx); st32(a+20,n*0x100);
        return 0;
    }
    if (op==Op::State) {
        if (a==b || !outside(a,4,p,end) || !outside(b,4,p,end)) return bad;
        st32(a,ld32(local)); st32(b,ld32(peer));
        return 0;
    }
    if (op==Op::Open) {
        if (state==3) return bad;
        st32(local+0x100,0); st32(local+0x180,0);
        st32(local,opened); st32(p+0x44,3);
        return 0;
    }
    if (state!=3 || ld32(local)!=opened) return bad;
    if (op==Op::Close) {
        st32(local,closed); st32(p+0x44,2);
        return 0;
    }
    if (ld32(peer)!=opened) return bad;
    const bool receive = op==Op::Receive;
    const auto side = receive ? peer : local;
    const auto r = ld32(side+0x100), w = ld32(side+0x180);
    if (w-r > n) return bad;
    if (receive) {
        if (r==w || !outside(a,0x88,p,end)) return bad;
        const auto pos = rx+(r%n)*0x100, type = ld32(pos), size = ld32(pos+4);
        if (type>2 || size>0x80 ||
            (type==1 && (size!=0x28 || !vector_ptr(pos+8))) ||
            (type==2 && (size!=4 || !vector_ptr(ld32(pos+8))))) return bad;
        std::memset(mem::ptr(a),0,0x88);
        std::memcpy(mem::ptr(a),mem::ptr(pos),8+size);
        st32(side+0x100,r+1);
        return 0;
    }
    if (w-r==n) return bad;
    const auto pos = tx+(w%n)*0x100;
    if (op==Op::Send) {
        if (!b || b>0xf8 || !cafe_sync::mapped(a,b)) return bad;
        std::memmove(mem::ptr(pos+8),mem::ptr(a),b);
        st32(pos,0); st32(pos+4,b);
    } else if (op==Op::Spec) {
        if (!vector_ok(b,d)) return bad;
        std::memmove(mem::ptr(pos+16),mem::ptr(b),8*d);
        std::memset(mem::ptr(pos+16+8*d),0,8*(4-d));
        st32(pos,1); st32(pos+4,0x28); st32(pos+8,a); st32(pos+12,d);
    } else {
        if (!vector_ptr(a)) return bad;
        st32(pos,2); st32(pos+4,4); st32(pos+8,a);
    }
    st32(side+0x180,w+1);
    return 0;
}
}
HLE(coreinit, smdPpcInit) { ret(c, cafe_smd::request(c, cafe_smd::Op::Init)); }
HLE(coreinit, smdPpcOpen) { ret(c, cafe_smd::request(c, cafe_smd::Op::Open)); }
HLE(coreinit, smdPpcClose) { ret(c, cafe_smd::request(c, cafe_smd::Op::Close)); }
HLE(coreinit, smdPpcGetCtrlTableVectors) { ret(c, cafe_smd::request(c, cafe_smd::Op::Vectors)); }
HLE(coreinit, smdPpcGetInterfaceState) { ret(c, cafe_smd::request(c, cafe_smd::Op::State)); }
HLE(coreinit, smdPpcSendMessage) { ret(c, cafe_smd::request(c, cafe_smd::Op::Send)); }
HLE(coreinit, smdPpcSendVectorSpec) { ret(c, cafe_smd::request(c, cafe_smd::Op::Spec)); }
HLE(coreinit, smdPpcSendVector) { ret(c, cafe_smd::request(c, cafe_smd::Op::Vector)); }
HLE(coreinit, smdPpcReceive) { ret(c, cafe_smd::request(c, cafe_smd::Op::Receive)); }
