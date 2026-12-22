// SPDX-License-Identifier: MPL-2.0
// Guest-owned community records. Field layout from the Cafe nn_olv community
// types documented by Cemu. These readers require no connected session.
namespace cafe_community {
constexpr uint32_t ok=(17u<<20)|0x80u;
constexpr uint32_t invalid=olv_error(204), small=olv_error(203);
static bool output(uint32_t p, uint32_t n) {
    return cafe_sync::mapped(p,n) &&
        ((p>=mem::kMem2Start && p<mem::kRuntimeEnd) || p>=mem::kFgBucket);
}
struct Record {
    uint32_t p;
    explicit Record(Cpu* c):p(arg(c,0)) {
        if ((p&3) || !cafe_sync::mapped(p,0x12000)) p=0;
    }
    uint32_t word(unsigned off) const { return p ? ld32(p+off) : 0; }
    bool has(unsigned mask) const { return (word(0)&mask)!=0; }
    uint32_t length() const {
        auto n=word(0x714);
        return has(4) && n<=1024 ? n : 0;
    }
    uint32_t app(Cpu* c) const {
        auto dst=arg(c,1), written=arg(c,2), cap=arg(c,3);
        if (!p || !dst || (written && !writable_count(written))) return invalid;
        if (!cap) return small;
        if (!has(4) || word(0x714)>1024) return kMissingData;
        auto n=length();
        if (n>cap) n=cap;
        if (!output(dst,n)) return invalid;
        std::memmove(mem::ptr(dst),mem::ptr(p+0x314),n);
        if (written) st32(written,n);
        return ok;
    }
    uint32_t text(Cpu* c, bool title) const {
        auto dst=arg(c,1), count=arg(c,2);
        if (!p || !dst || (dst&1)) return invalid;
        if (!count) return small;
        if (!has(title?1:2)) return kMissingData;
        if (count>0x10000 || !output(dst,count*2)) return invalid;
        const auto src=p+(title?12:0x110);
        auto limit=title?word(0x10c):256u;
        if (title && limit>128) return kMissingData;
        unsigned n=0;
        while (n<count && n<limit && ld16(src+2*n)) ++n;
        std::memmove(mem::ptr(dst),mem::ptr(src),n*2);
        if (count>n) std::memset(mem::ptr(dst+2*n),0,(count-n)*2);
        return ok;
    }
    uint32_t owner(Cpu* c) const {
        auto dst=arg(c,1);
        if (!p || !output(dst,96)) return invalid;
        if (!has(16)) return kMissingData;
        std::memmove(mem::ptr(dst),mem::ptr(p+0x10748),96);
        return ok;
    }
    uint32_t nickname() const {
        const auto name=p+0x107a8;
        if (p && ld16(name))
            for (unsigned i=1;i<32;++i) if (!ld16(name+2*i)) return name;
        return 0;
    }
};
}
HLE(nn_olv, GetAppDataSize__Q3_2nn3olv21UploadedCommunityDataCFv) { ret(c,cafe_community::Record(c).length()); }
HLE(nn_olv, GetAppDataSize__Q3_2nn3olv23DownloadedCommunityDataCFv) { ret(c,cafe_community::Record(c).length()); }
HLE(nn_olv, GetAppDataSize__Q3_2nn3olv31UploadedFavoriteToCommunityDataCFv) { ret(c,cafe_community::Record(c).length()); }
HLE(nn_olv, GetAppData__Q3_2nn3olv21UploadedCommunityDataCFPUcPUiUi) { ret(c,cafe_community::Record(c).app(c)); }
HLE(nn_olv, GetAppData__Q3_2nn3olv31UploadedFavoriteToCommunityDataCFPUcPUiUi) { ret(c,cafe_community::Record(c).app(c)); }
HLE(nn_olv, GetCommunityId__Q3_2nn3olv21UploadedCommunityDataCFv) { ret(c,cafe_community::Record(c).word(4)); }
HLE(nn_olv, GetCommunityId__Q3_2nn3olv31UploadedFavoriteToCommunityDataCFv) { ret(c,cafe_community::Record(c).word(4)); }
HLE(nn_olv, GetDescriptionText__Q3_2nn3olv21UploadedCommunityDataCFPwUi) { ret(c,cafe_community::Record(c).text(c,false)); }
HLE(nn_olv, GetDescriptionText__Q3_2nn3olv23DownloadedCommunityDataCFPwUi) { ret(c,cafe_community::Record(c).text(c,false)); }
HLE(nn_olv, GetDescriptionText__Q3_2nn3olv31UploadedFavoriteToCommunityDataCFPwUi) { ret(c,cafe_community::Record(c).text(c,false)); }
HLE(nn_olv, GetOwnerMiiData__Q3_2nn3olv23DownloadedCommunityDataCFP12FFLStoreData) { ret(c,cafe_community::Record(c).owner(c)); }
HLE(nn_olv, GetOwnerMiiNickname__Q3_2nn3olv23DownloadedCommunityDataCFv) { ret(c,cafe_community::Record(c).nickname()); }
HLE(nn_olv, GetOwnerPid__Q3_2nn3olv21UploadedCommunityDataCFv) { ret(c,cafe_community::Record(c).word(8)); }
HLE(nn_olv, GetOwnerPid__Q3_2nn3olv23DownloadedCommunityDataCFv) { ret(c,cafe_community::Record(c).word(8)); }
HLE(nn_olv, GetOwnerPid__Q3_2nn3olv31UploadedFavoriteToCommunityDataCFv) { ret(c,cafe_community::Record(c).word(8)); }
HLE(nn_olv, GetTitleText__Q3_2nn3olv21UploadedCommunityDataCFPwUi) { ret(c,cafe_community::Record(c).text(c,true)); }
HLE(nn_olv, GetTitleText__Q3_2nn3olv23DownloadedCommunityDataCFPwUi) { ret(c,cafe_community::Record(c).text(c,true)); }
HLE(nn_olv, GetTitleText__Q3_2nn3olv31UploadedFavoriteToCommunityDataCFPwUi) { ret(c,cafe_community::Record(c).text(c,true)); }
HLE(nn_olv, TestFlags__Q3_2nn3olv21UploadedCommunityDataCFUi) { ret(c,cafe_community::Record(c).has(arg(c,1))); }
HLE(nn_olv, TestFlags__Q3_2nn3olv23DownloadedCommunityDataCFUi) { ret(c,cafe_community::Record(c).has(arg(c,1))); }
HLE(nn_olv, TestFlags__Q3_2nn3olv31UploadedFavoriteToCommunityDataCFUi) { ret(c,cafe_community::Record(c).has(arg(c,1))); }
