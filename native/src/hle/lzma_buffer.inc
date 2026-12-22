// SPDX-License-Identifier: MPL-2.0
// Raw LZMA1, one buffer at a time (LZMA SDK 9.20 LzmaLib.h).
// The caller's output is the history window. Only probability tables are
// allocated locally. No native pointers or callback addresses cross the ABI.
namespace cafe_lz {
struct Probability { uint16_t p=1024; };
struct Input {
    const uint8_t* data;
    Word length,used=0,range=~0u,code=0;
    bool shortRead=false;
    void refill(){
        if(range>=0x1000000||shortRead)return;
        if(used==length){shortRead=true;return;}
        range<<=8;code=(code<<8)|data[used++];
    }
    unsigned bit(Probability& model){
        if(shortRead)return 0;
        Word split=(range>>11)*model.p;
        unsigned b=code>=split;
        if(b){
            code-=split;range-=split;
            model.p-=model.p>>5;
        }else{
            range=split;
            model.p+=(2048-model.p)>>5;
        }
        refill();return b;
    }
    Word direct(unsigned bits){
        Word result=0;
        for(unsigned i=0;i<bits&&!shortRead;i++){
            range>>=1;bool one=code>=range;
            if(one)code-=range;
            result=(result<<1)|Word(one);
            refill();
        }
        return result;
    }
    Word tree(Probability* model,unsigned n,bool reverse=false){
        unsigned index=1,value=0;
        for(unsigned k=0;k<n;++k){
            auto b=bit(model[index]);index=index*2+b;
            if(reverse)value|=b<<k;
        }
        return reverse?value:index-(1u<<n);
    }
};
struct Length {
    Probability high[256],low[16][8],mid[16][8],more,large;
    Word read(Input& in,unsigned position){
        if(!in.bit(more))return 2+in.tree(low[position],3);
        if(!in.bit(large))return 10+in.tree(mid[position],3);
        return 18+in.tree(high,8);
    }
};
struct Window {
    Probability match[12][16],repeat[12],branch[12][3],many[12][16];
    Probability slot[4][64],near[10][32],align[16];
    Length length[2];
    Word distance(Input& in,Word n){
        Word id=in.tree(slot[std::min(n-2,3u)],6);
        if(id<4)return id;
        unsigned bits=(id/2)-1;
        Word base=(2u+(id&1))<<bits;
        if(id<14)return base+in.tree(near[id-4],bits,true);
        Word high=in.direct(bits-4);
        return base+(high<<4)+in.tree(align,4,true);
    }
    Word unpack(Input& in,uint8_t* out,Word limit,Word& pos,const Props& props){
        if(in.length<5)return 6;
        if(in.data[0])return 1;
        in.used=5;
        for(int i=1;i<=4;++i)in.code=in.code*256+in.data[i];
        if(in.code==0xffffffffu)return 1;
        size_t contexts=size_t(1)<<(props.lc+props.lp);
        std::unique_ptr<Probability[]> literals(new(std::nothrow) Probability[contexts*768]);
        if(!literals)return 2;
        Word rep[4]{1,1,1,1};
        unsigned state=0;
        while(pos<limit){
            unsigned index=pos&((1u<<props.pb)-1);
            if(!in.bit(match[state][index])){
                Word prev=pos?out[pos-1]:0;
                unsigned ctx=((pos&((1u<<props.lp)-1))<<props.lc)+(prev>>(8-props.lc));
                auto* probs=literals.get()+768*ctx;
                unsigned v=1;
                if(state>=7){
                    if(rep[0]>pos)return 1;
                    unsigned back=out[pos-rep[0]];
                    while(v<256){
                        unsigned hint=(back>>7)&1u;
                        auto b=in.bit(probs[256+256*hint+v]);
                        v=2*v+b;back<<=1;
                        if(b!=hint)break;
                    }
                }
                while(v<256)v=2*v+in.bit(probs[v]);
                if(in.shortRead)return 6;
                out[pos++]=uint8_t(v);
                state=state<4?0:state<10?state-3:state-6;
                continue;
            }
            Word n=0;
            if(!in.bit(repeat[state])){
                n=length[0].read(in,index);
                auto d=distance(in,n);
                if(in.shortRead)return 6;
                if(d==UINT32_MAX)return in.code?1:0;
                rep[3]=rep[2];rep[2]=rep[1];rep[1]=rep[0];rep[0]=d+1;
                state=state<7?7:10;
            }else{
                if(!in.bit(branch[state][0])){
                    if(!in.bit(many[state][index]))n=1;
                }else{
                    unsigned which=!in.bit(branch[state][1])?1:2+in.bit(branch[state][2]);
                    auto chosen=rep[which];
                    for(;which;--which)rep[which]=rep[which-1];
                    rep[0]=chosen;
                }
                if(n==1)state=state<7?9:11;
                else{n=length[1].read(in,index);state=state<7?8:11;}
            }
            if(in.shortRead)return 6;
            if(rep[0]>pos||rep[0]>props.dictionary)return 1;
            n=std::min(n,limit-pos);
            while(n--){out[pos]=out[pos-rep[0]];++pos;}
        }
        return 0;
    }
};
static Word decode(Cpu* c){
    auto dst=arg(c,0),outLen=arg(c,1),src=arg(c,2),inLen=arg(c,3);
    if(!record(outLen,4)||!record(inLen,4)||inLen==outLen)return bad;
    Word room=ld32(outLen),bytes=ld32(inLen);
    if(!writable(dst,std::max(room,1u))||!cafe_sync::mapped(src,std::max(bytes,1u)))return bad;
    auto overlap=[](Word p,Word a,Word q,Word b){
        return p<uint64_t(q)+b&&q<uint64_t(p)+a;
    };
    if(overlap(src,bytes,dst,room)||overlap(dst,room,outLen,4)||overlap(dst,room,inLen,4))return bad;
    Props props;
    Word rc=props.parse(arg(c,4),arg(c,5));
    if(rc)return rc;
    Input input{reinterpret_cast<const uint8_t*>(mem::ptr(src)),bytes};
    std::unique_ptr<Window> decoder(new(std::nothrow) Window());
    if(!decoder)return 2;
    Word count=0;
    rc=decoder->unpack(input,reinterpret_cast<uint8_t*>(mem::ptr(dst)),room,count,props);
    st32(outLen,count);st32(inLen,input.used);
    return rc;
}
}
HLE(lzma920, LzmaUncompress){ret(c,cafe_lz::decode(c));}
