// SPDX-License-Identifier: MPL-2.0
// LZMA SDK 9.20 match finder. References, cyclic nodes and output distances
// use 32-bit big-endian guest words. Never dereference a guest vtable on host.
namespace cafe_match {
using namespace cafe_encode;
constexpr W recordSize=112+256*4;
static bool record(W p){return !(p&3)&&writable(p,recordSize);}
struct Buffers {
    Allocator alloc;
    W window{},size{},table{},tables{},history{},width{},match{},before{},after{},mask{},fixed{},hashes{};
    bool direct{},tree{},busy{};
    void release(Cpu* c){
        alloc.give(c,table);
        if(!direct)alloc.give(c,window);
    }
    bool valid(W g) const {
        return record(g)&&ld32(g+24)==history+1&&ld32(g+28)==match&&
            ld32(g+32)==table&&ld32(g+36)==table+hashes*4&&ld32(g+40)==mask&&
            ld32(g+48)==window&&ld32(g+64)==before&&ld32(g+68)==after&&
            ld32(g+72)==width&&bool(ld32(g+76))==direct&&bool(ld32(g+84))==tree;
    }
};
static std::mutex lock;
struct Slot {W address{};Buffers data;};
static std::array<Slot,32> slots;
struct Loan {
    W g;Slot* held{};
    explicit Loan(W p):g(p) {
        std::lock_guard hold(lock);
        for(auto& slot:slots)if(p&&slot.address==p&&!slot.data.busy&&slot.data.valid(p)){
            held=&slot;slot.data.busy=true;break;
        }
    }
    ~Loan(){if(held){std::lock_guard hold(lock);held->data.busy=false;}}
};
static void destroy(Cpu* c,W g){
    if(!callback_space(c))return;
    Buffers old;
    {
        std::lock_guard hold(lock);
        for(auto& s:slots)if(g&&s.address==g&&!s.data.busy){
            old=s.data;s={};
            st32(g+32,0);st32(g+36,0);
            if(!old.direct)st32(g+48,0);
            break;
        }
    }
    old.release(c);
}
// Reserve the slot across guest allocator calls without holding the registry
// mutex. Until commit, failure leaves the original finder and ownership intact.
struct Creation {
    Slot* target{};
    Buffers previous;
    explicit Creation(W g) {
        std::lock_guard hold(lock);
        for(auto& slot:slots){
            if(slot.address==g){target=&slot;break;}
            if(!slot.address)target=&slot;
        }
        if(!target||target->data.busy){target=nullptr;return;}
        previous=target->data;
        target->address=g;
        target->data.busy=true;
    }
    ~Creation(){
        if(!target)return;
        std::lock_guard hold(lock);
        target->data.busy=false;
        if(!target->data.table)target->address=0;
    }
    bool conflicts(W p,W n) const {
        return overlaps(p,n,previous.table,4*previous.tables)||
            (!previous.direct&&overlaps(p,n,previous.window,previous.size));
    }
};
static W create(Cpu* c){
    W g=arg(c,0),h=arg(c,1),prefix=arg(c,2),maximum=arg(c,3),suffix=arg(c,4);
    Buffers b;
    if(!record(g)||!h||h>(1u<<27)||!maximum||maximum>65536||
       !callback_space(c)||!b.alloc.bind(arg(c,5)))return 0;
    b.direct=ld32(g+76)!=0;b.tree=ld32(g+84)!=0;b.width=ld32(g+72);
    if(b.width<2||b.width>4)return 0;
    b.history=h;b.match=maximum;
    const auto extra=uint64_t(prefix)+maximum+suffix;
    const auto block=uint64_t(h)+1+extra+(h>>1)+extra/2+(1<<19);
    if(block>mem::kMem2End-mem::kMem2Start)return 0;
    b.size=W(block);b.before=h+prefix+1;b.after=maximum+suffix;
    b.mask=65535;
    if(b.width>2){
        W m=h-1;
        for(unsigned shift:{1u,2u,4u,8u})m|=m>>shift;
        m=(m>>1)|65535;
        b.mask=m>(1<<24)?(b.width==3?(1u<<24)-1:m>>1):m;
        b.fixed=1024+(b.width==4?65536:0);
    }
    b.hashes=b.mask+1+b.fixed;
    b.tables=b.hashes+(h+1)*(b.tree?2:1);
    if(b.tables>(mem::kMem2End-mem::kMem2Start)/4)return 0;
    Creation change(g);
    if(!change.target)return 0;
    auto& previous=change.previous;
    const bool same=previous.alloc.object==b.alloc.object&&previous.alloc.get==b.alloc.get&&
                    previous.alloc.drop==b.alloc.drop;
    const bool keepWindow=same&&!b.direct&&!previous.direct&&previous.size==b.size;
    const bool keepTable=same&&previous.tables==b.tables;
    Buffers acquired;
    acquired.alloc=b.alloc;
    if(b.direct){
        b.window=ld32(g+48);b.size=ld32(g+80);
        if(!cafe_sync::mapped(b.window,std::max(b.size,1u))||change.conflicts(b.window,b.size))return 0;
    }else if(keepWindow)b.window=previous.window;
    else{
        b.window=b.alloc.take(c,b.size);
        if(!b.window||change.conflicts(b.window,b.size))return 0;
        acquired.window=b.window;
    }
    if(overlaps(g,recordSize,b.window,b.size)){acquired.release(c);return 0;}
    if(keepTable)b.table=previous.table;
    else{
        b.table=b.alloc.take(c,4*b.tables);
        if(!b.table||change.conflicts(b.table,4*b.tables)||
           overlaps(b.table,4*b.tables,b.window,b.size)){
            acquired.release(c);return 0;
        }
        acquired.table=b.table;
    }
    if(overlaps(b.table,4*b.tables,g,recordSize)){acquired.release(c);return 0;}
    {
        std::lock_guard hold(lock);
        b.busy=true;
        change.target->data=b;
        st32(g+24,h+1);st32(g+28,maximum);
        st32(g+32,b.table);st32(g+36,b.table+4*b.hashes);st32(g+40,b.mask);
        st32(g+48,b.window);st32(g+60,W(block));st32(g+64,b.before);st32(g+68,b.after);
        st32(g+92,h);st32(g+96,b.fixed);st32(g+100,b.hashes);st32(g+104,b.tables-b.hashes);
    }
    if(keepWindow)previous.window=0;
    if(keepTable)previous.table=0;
    previous.release(c);return 1;
}
static void limits(W g,const Buffers& b){
    W pos=ld32(g+4),end=ld32(g+12),cyc=ld32(g+20);
    if(end<pos||cyc>b.history){st32(g+108,bad);return;}
    W n=end-pos;
    st32(g+16,std::min(n,b.match));
    st32(g+8,pos+std::min({~pos,b.history+1-cyc,n>b.after?n-b.after:W(n!=0)}));
}
static void refill(Cpu* c,W g,const Buffers& b){
    if(ld32(g+56)||ld32(g+108))return;
    W pos=ld32(g+4),end=ld32(g+12),at=ld32(g);
    if(end<pos||at<b.window||uint64_t(at-b.window)+end-pos>b.size){st32(g+108,bad);return;}
    if(b.direct){
        W rem=ld32(g+80);
        if(rem>b.size-(at-b.window)-(end-pos)){st32(g+108,bad);return;}
        W n=std::min(rem,~end);
        st32(g+80,rem-n);st32(g+12,end+n);st32(g+56,rem==n);return;
    }
    W v=ld32(g+52),read=cb(v),sp=c->r[1];
    if(!read||!callback_space(c,32)){st32(g+108,SZ_ERROR_READ);return;}
    if(b.size-(at-b.window)<=b.after && at-b.window>=b.before){
        std::memmove(mem::ptr(b.window),mem::ptr(at-b.before),b.before+(end-pos));
        at=b.window+b.before;st32(g,at);
    }
    while(end-pos<=b.after){
        W room=std::min(~end,b.size-(at-b.window)-(end-pos));
        if(!room)break;
        W storage=sp-16;
        st32(storage,room);
        W rc;
        {
            struct Restore {Cpu* cpu;W sp;~Restore(){cpu->r[1]=sp;}} restore{c,sp};
            c->r[1]=sp-32;
            rc=guest_call(c,read,{v,at+(end-pos),storage});
        }
        W n=ld32(storage);
        if(rc||n>room){st32(g+108,rc?rc:SZ_ERROR_READ);return;}
        if(!n){st32(g+56,1);return;}
        end+=n;st32(g+12,end);
    }
}
static void init(Cpu* c) {
    W g=arg(c,0);Loan row(g);
    if(!row.held)return;
    const auto& b=row.held->data;
    std::memset(mem::ptr(b.table),0,4*b.tables);
    st32(g+20,0);st32(g,b.window);st32(g+4,b.history+1);st32(g+12,b.history+1);
    st32(g+108,0);st32(g+56,0);
    refill(c,g,b);limits(g,b);
}
struct Matches {
    W out{},count{},best{};
    void offer(W n,W delta) {
        if(n<=best)return;
        best=n;
        if(!out)return;
        st32(out+count*4,n);st32(out+count*4+4,delta-1);count+=2;
    }
};
static void walk(W at,W bound,W len,W last,W pos,W nodes,W ring,W size,W cut,bool tree,Matches& m){
    W left=nodes+ring*8,right=left+4;
    if(!tree)st32(nodes+ring*4,last);
    W common0=0,common1=0;
    while(cut--&&last&&last<pos){
        W delta=pos-last;
        if(delta>=size||delta>bound)break;
        W prev=nodes+((ring+size-delta)%size)*(tree?8:4);
        W n=std::min(common0,common1);
        while(n<len&&ld8(at+n)==ld8(at-delta+n))++n;
        m.offer(n,delta);
        if(n==len){
            if(tree){st32(left,ld32(prev));st32(right,ld32(prev+4));}
            return;
        }
        if(!tree){last=ld32(prev);continue;}
        if(ld8(at-delta+n)<ld8(at+n)){st32(left,last);left=prev+4;last=ld32(left);common1=n;}
        else{st32(right,last);right=prev;last=ld32(right);common0=n;}
    }
    if(tree){st32(left,0);st32(right,0);}
}
static W specific(Cpu* c){
    W n=arg(c,0),last=arg(c,1),pos=arg(c,2),at=arg(c,3),nodes=arg(c,4),ring=arg(c,5),size=arg(c,6);
    if(!stack(c,2))return 0;
    W out=extra(c,0),best=extra(c,1);
    if(!n||n>65536||size>(1u<<27)||ring>=size||(nodes&3)||!writable(nodes,size*8)||
       (out&3)||!writable(out,n*8)||!cafe_sync::mapped(at,n))return 0;
    W history=0;
    for(W low:{mem::kMem2Start,mem::kRuntimeStart,mem::kFgBucket,mem::kMem1,0x10000u})
        if(at>=low&&cafe_sync::mapped(low,at-low+1)){history=at-low;break;}
    Matches m{out,0,best};
    walk(at,history,n,last,pos,nodes,ring,size,std::min(arg(c,7),size),true,m);
    return out+4*m.count;
}
static W step(Cpu* c,bool zip,bool tree,bool skip){
    W g=arg(c,0),result=arg(c,1),repeat=skip?result:1;
    Loan row(g);if(!row.held)return 0;
    const auto& b=row.held->data;
    if(zip&&tree!=b.tree)return 0;
    for(W j=0;j<repeat;++j){
        W pos=ld32(g+4),at=ld32(g),end=ld32(g+12),ring=ld32(g+20);
        if(!b.valid(g)||ld32(g+108)||pos>=end||ring>b.history||at<b.window||
           uint64_t(at-b.window)+(end-pos)>b.size)return 0;
        W available=std::min(end-pos,b.match),width=zip?3:b.width;
        Matches m{skip?0:result,0,zip?2u:1u};
        if(!skip&&((result&3)||!writable(result,available*8)))return 0;
        if(available>=width){
            W a=ld8(at),x=ld8(at+1);
            auto crc=[&](W v){return ld32(g+112+4*v);};
            auto insert=[&](W index){
                W address=b.table+index*4,last=ld32(address);
                st32(address,pos);return last;
            };
            W hash=a|(x<<8);
            if(zip)hash=((a<<8|ld8(at+2))^crc(x))&65535;
            else if(width>=3){
                W seed=crc(a)^x,h2=insert(seed&1023);
                seed^=W(ld8(at+2))<<8;
                W h3=width==4?insert(1024+(seed&65535)):0;
                if(width==4)seed^=crc(ld8(at+3))<<5;
                hash=b.fixed+(seed&b.mask);
                W first=0;
                auto small=[&](W last,W min){
                    if(!last||last>=pos||pos-last>b.history||pos-last>at-b.window)return;
                    W delta=pos-last;
                    if(std::memcmp(mem::ptr(at),mem::ptr(at-delta),min))return;
                    if(first&&first!=delta)m.offer(2,first);
                    first=delta;
                };
                small(h2,2);if(h3!=h2)small(h3,3);
                if(first){W len=2;while(len<available&&ld8(at+len)==ld8(at-first+len))++len;m.offer(len,first);}
            }
            W last=insert(hash);
            walk(at,at-b.window,available,last,pos,b.table+4*b.hashes,ring,b.history+1,
                 std::min(ld32(g+44),b.history+1),b.tree,m);
        }
        st32(g,at+1);st32(g+4,pos+1);st32(g+20,ring==b.history?0:ring+1);
        if(pos+1==UINT32_MAX){
            W sub=(UINT32_MAX-b.history-1)&~1023u;
            for(W k=0;k<b.tables;++k){auto p=b.table+4*k,v=ld32(p);st32(p,v>sub?v-sub:0);}
            st32(g+4,pos+1-sub);st32(g+12,end-sub);
        }
        if(end-pos-1<=b.after)refill(c,g,b);
        limits(g,b);
        if(!skip)return m.count;
    }
    return 0;
}
static void available(Cpu* c){
    W g=arg(c,0);Loan loan(g);ret(c,loan.held&&ld32(g+12)>ld32(g+4)?ld32(g+12)-ld32(g+4):0);
}
static void index(Cpu* c){
    W g=arg(c,0);Loan loan(g);
    if(!loan.held)return ret(c,0);
    auto& b=loan.held->data;
    int64_t at=int64_t(ld32(g))+int32_t(arg(c,1));
    ret(c,at>=b.window&&at<int64_t(b.window)+b.size?ld8(W(at)):0);
}
static void pointer(Cpu* c){W g=arg(c,0);Loan row(g);ret(c,row.held?ld32(g):0);}
static void get(Cpu* c){ret(c,step(c,false,false,false));}
static void skip(Cpu* c){step(c,false,false,true);}
static void vtable(Cpu* c){
    W p=arg(c,1);
    if(!record(arg(c,0))||(p&3)||!writable(p,24))return;
    static const std::array<W,6> functions{
        dispatch::register_host(init,"MatchFinder_Init"),dispatch::register_host(index,"MatchFinder_GetIndexByte"),
        dispatch::register_host(available,"MatchFinder_GetNumAvailableBytes"),dispatch::register_host(pointer,"MatchFinder_GetPointerToCurrentPos"),
        dispatch::register_host(get,"MatchFinder_GetMatches"),dispatch::register_host(skip,"MatchFinder_Skip")};
    for(unsigned i=0;i<6;++i)st32(p+4*i,functions[i]);
}
}
HLE(lzma920,MatchFinder_Create){ret(c,cafe_match::create(c));}
HLE(lzma920,MatchFinder_Init){cafe_match::init(c);}
HLE(lzma920,MatchFinder_Free){cafe_match::destroy(c,arg(c,0));}
HLE(lzma920,MatchFinder_CreateVTable){cafe_match::vtable(c);}
HLE(lzma920,MatchFinder_ReadIfRequired){
    auto g=arg(c,0);cafe_match::Loan row(g);
    if(row.held){auto& b=row.held->data;cafe_match::refill(c,g,b);cafe_match::limits(g,b);}
}
HLE(lzma920,Bt3Zip_MatchFinder_GetMatches){ret(c,cafe_match::step(c,true,true,false));}
HLE(lzma920,Hc3Zip_MatchFinder_GetMatches){ret(c,cafe_match::step(c,true,false,false));}
HLE(lzma920,Bt3Zip_MatchFinder_Skip){cafe_match::step(c,true,true,true);}
HLE(lzma920,Hc3Zip_MatchFinder_Skip){cafe_match::step(c,true,false,true);}
HLE(lzma920,GetMatchesSpec1){ret(c,cafe_match::specific(c));}
