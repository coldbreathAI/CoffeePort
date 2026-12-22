// SPDX-License-Identifier: MPL-2.0
// Guest-only IPv4 resolution. Layout and result codes follow WUT netdb.h,
// sys/socket.h and netinet/in.h. No input is passed to the host resolver.
namespace cafe_resolver {
constexpr unsigned block=128, stride=64;
struct Slot { uint32_t address{}, release{}; bool used{}; };
static Slot defaults[32], custom[32];
static uint32_t allocator{}, deallocator{};
static std::mutex guard;
static thread_local uint32_t reverse{};
static bool node(uint32_t src, uint32_t& ip, bool numeric) {
    if (!src) return false;
    constexpr char local[]="localhost";
    if (!numeric && cafe_sync::mapped(src,sizeof(local))) {
        bool match=true;
        for (unsigned i=0;i<sizeof(local);++i) {
            unsigned ch=ld8(src+i);
            if (ch>='A' && ch<='Z') ch+=32;
            if (ch!=unsigned(local[i])) match=false;
        }
        if (match) { ip=0x7f000001; return true; }
    }
    return read_ipv4(src,ip);
}
static unsigned dotted(uint32_t ip,char (&text)[16]) {
    return 1+std::snprintf(text,sizeof(text),"%u.%u.%u.%u",
        ip>>24,(ip>>16)&255,(ip>>8)&255,ip&255);
}
static uint32_t reserve(Cpu* c) {
    uint32_t alloc,release;
    {
        std::lock_guard hold(guard);
        alloc=allocator; release=deallocator;
        if (!alloc) {
            for (auto& s:defaults) if (!s.used) {
                if (!s.address) s.address=mem::runtime_alloc(block,8);
                s.used=bool(s.address);
                return s.address;
            }
            return 0;
        }
    }
    auto p=guest_call(c,alloc,{block});
    if (!p || (p&3) || !writable_buffer(p,block)) return 0;
    {
        std::lock_guard hold(guard);
        for (const auto& s:custom) if (s.address==p) return 0;
        for (auto& s:custom) if (!s.used) {
            s={p,release,true};
            return p;
        }
    }
    guest_call(c,release,{p});
    return 0;
}
static void freeInfo(Cpu* c,uint32_t p) {
    uint32_t fn=0;
    {
        std::lock_guard hold(guard);
        for (auto& s:defaults) if (s.used && s.address==p) { s.used=false; return; }
        for (auto& s:custom) if (s.used && s.address==p) {
            fn=s.release;
            s={};
            break;
        }
    }
    if (fn) guest_call(c,fn,{p});
}
static uint32_t resolve(Cpu* c) {
    const auto host=arg(c,0), service=arg(c,1), hints=arg(c,2), out=arg(c,3);
    if ((out&3) || !writable_buffer(out,4)) return 4;
    if (!host && !service) return 8;
    uint32_t flags=0, type=0, protocol=0, port=0;
    if (hints) {
        if ((hints&3) || !cafe_sync::mapped(hints,32)) return 12;
        flags=ld32(hints);
        if (flags&~7u) return 3;
        const auto family=ld32(hints+4);
        if (family && family!=2) return 5;
        type=ld32(hints+8); protocol=ld32(hints+12);
        if (type>2) return 10;
        if (protocol && protocol!=6 && protocol!=17) return 13;
        if (protocol && type && (protocol==6)!=(type==1)) return 12;
        if (protocol) type=protocol==6?1:2;
    }
    if (service) {
        for (unsigned i=0;;++i) {
            if (i>5 || !cafe_sync::mapped(service,i+1)) return 9;
            unsigned ch=ld8(service+i);
            if (!ch && i) break;
            if (ch<'0'||ch>'9') return 9;
            port=10*port+(ch-'0');
            if (port>65535) return 9;
        }
    }
    uint32_t ip=flags&1?0:0x7f000001;
    if (host && !node(host,ip,flags&4)) return 8;
    const auto p=reserve(c);
    if (!p) return 6;
    if (p<out+4 && out<p+block) { freeInfo(c,p); return 4; }
    std::memset(mem::ptr(p),0,block);
    for (unsigned i=0;i<(type?1u:2u);++i) {
        const auto r=p+i*stride, kind=type?type:i+1;
        st32(r,flags); st32(r+4,2); st32(r+8,kind); st32(r+12,kind==1?6:17);
        st32(r+16,16); st32(r+24,r+32);
        st16(r+32,2); st16(r+34,uint16_t(port)); st32(r+36,ip);
        if (!i && !type) st32(r+28,r+stride);
        if (!i && (flags&2)) {
            char name[16];
            auto n=dotted(ip,name);
            std::memcpy(mem::ptr(r+48),name,n);
            st32(r+20,r+48);
        }
    }
    st32(out,p);
    return 0;
}
static uint32_t format(Cpu* c) {
    auto sa=arg(c,0), host=arg(c,2), hn=arg(c,3), serv=arg(c,4), sn=arg(c,5), flags=arg(c,6);
    if ((sa&1) || arg(c,1)<16 || !cafe_sync::mapped(sa,16) || ld16(sa)!=2) return 5;
    if (flags&~11u) return 3;
    if ((!host || !hn) && (!serv || !sn)) return 8;
    char address[16], number[6];
    auto a=dotted(ld32(sa+4),address);
    auto b=1u+std::snprintf(number,sizeof(number),"%u",unsigned(ld16(sa+2)));
    if ((host && hn && (hn<a || !writable_buffer(host,a))) ||
        (serv && sn && (sn<b || !writable_buffer(serv,b)))) return 14;
    if (host && hn) std::memcpy(mem::ptr(host),address,a);
    if (serv && sn) std::memcpy(mem::ptr(serv),number,b);
    return 0;
}
static uint32_t localHost(uint32_t ip) {
    if (ip!=0x7f000001) return 0;
    if (!reverse) reverse=mem::runtime_alloc(48,4);
    auto p=reverse;
    if (!p) return 0;
    std::memset(mem::ptr(p),0,48);
    st32(p,p+36); st32(p+4,p+20); st32(p+8,2); st32(p+12,4); st32(p+16,p+24);
    st32(p+24,p+32); st32(p+32,ip);
    std::memcpy(mem::ptr(p+36),"localhost",10);
    return p;
}
}
HLE(nsysnet, getaddrinfo) { ret(c,cafe_resolver::resolve(c)); }
HLE(nsysnet, freeaddrinfo) { cafe_resolver::freeInfo(c,arg(c,0)); }
HLE(nsysnet, getnameinfo) { ret(c,cafe_resolver::format(c)); }
HLE(nsysnet, gethostbyaddr) {
    auto p=arg(c,0);
    if (arg(c,2)==2 && arg(c,1)==4 && cafe_sync::mapped(p,4)) {
        auto host=cafe_resolver::localHost(ld32(p));
        if (host) { ret(c,host); return; }
    }
    no_socket(c,0);
}
HLE(nsysnet, gethostbyname) {
    uint32_t ip=0;
    if (cafe_resolver::node(arg(c,0),ip,false)) {
        auto host=cafe_resolver::localHost(ip);
        if (host) { ret(c,host); return; }
    }
    no_socket(c,0);
}
HLE(nsysnet, inet_ntoa_r) {
    char address[16];
    auto p=arg(c,1), n=cafe_resolver::dotted(arg(c,0),address);
    if (!writable_buffer(p,n)) { ret(c,0); return; }
    std::memcpy(mem::ptr(p),address,n);
    ret(c,p);
}
HLE(nsysnet, gai_strerror) {
    static constexpr const char* text[]={"Success","Address family unavailable","Temporary failure","Invalid flags",
        "Resolution failed","Unsupported family","Out of memory","No address","Unknown host or service",
        "Unsupported service","Unsupported socket type","System error","Invalid hints","Unsupported protocol",
        "Buffer too small","Unknown error"};
    static const auto table=[](){
        auto base=mem::runtime_alloc(16*32,4);
        if (base) for (unsigned i=0;i<16;++i) {
            const char* s=text[i];
            std::memcpy(mem::ptr(base+32*i),s,std::strlen(s)+1);
        }
        return base;
    }();
    ret(c,table?table+32*(arg(c,0)<15?arg(c,0):15u):0u);
}
