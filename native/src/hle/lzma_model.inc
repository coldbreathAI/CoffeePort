// SPDX-License-Identifier: MPL-2.0
// LZMA SDK 9.20 and 25.01 use the same probability trees but enumerate them
// differently. Translate each node, leaving unused roots at the initial odds.
namespace cafe_stream {
using cafe_lz::Word;
constexpr unsigned legacyBase=1846, modernBase=1984;
static_assert(NUM_BASE_PROBS==modernBase && sizeof(CLzmaProb)==2);
constexpr auto legacy_indices() {
    std::array<unsigned short,legacyBase> index{};
    auto series=[&](unsigned slot,unsigned target,unsigned n){
        for(unsigned j=0;j<n;++j)index[slot+j]=static_cast<unsigned short>(target+j);
    };
    for(unsigned s=0;s<12;++s)for(unsigned p=0;p<16;++p){
        index[16*s+p]=1408+16*p+s;
        index[240+16*s+p]=128+16*p+s;
    }
    series(192,1680,48);
    series(432,1728,256);
    // Reverse-bit trees moved to a level order based on the low distance bits.
    auto reverse=[&](unsigned oldBase,unsigned newBase,unsigned bits) {
        for(unsigned depth=0;depth<bits;++depth){
            for(unsigned x=0;x<(1u<<depth);++x){
                unsigned rev=0;
                for(unsigned j=0;j<depth;++j)rev=rev*2+((x>>j)&1);
                index[oldBase+(1u<<depth)+x]=newBase+(1u<<depth)+rev;
            }
        }
    };
    for(unsigned slot=4;slot<14;++slot){
        unsigned depth=(slot>>1)-1,base=(2u|(slot&1))<<depth;
        reverse(688+base-slot-1,base,depth);
    }
    reverse(802,1664,4);
    for(unsigned tree=0;tree<2;++tree){
        auto old=818+tree*514,now=896-tree*512;
        index[old]=now;index[old+1]=now+8;
        for(unsigned p=0;p<16;++p){
            series(old+3+8*p,now+1+16*p,7);
            series(old+131+8*p,now+9+16*p,7);
        }
        series(old+258,now+256,256);
    }
    return index;
}
constexpr auto modelIndex=legacy_indices();
static void export_model(Word dest,const CLzmaDec& src) {
    for(unsigned i=0;i<legacyBase;++i)st16(dest+2*i,modelIndex[i]?src.probs[modelIndex[i]]:1024);
    for(unsigned i=modernBase;i<src.numProbs;++i)st16(dest+2*(legacyBase+i-modernBase),src.probs[i]);
}
}
