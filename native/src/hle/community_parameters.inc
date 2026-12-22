// SPDX-License-Identifier: MPL-2.0
// Guest-side nn_olv structures, independent of session availability.
// Field offsets and limits follow Cemu's community, initialization and post
// types and Decaf's UploadedDataBase. All stored pointers remain guest addresses.
namespace cafe_olv {
using cafe_community::invalid;
using cafe_community::ok;
using cafe_community::output;
using cafe_community::small;
constexpr uint32_t parameter=olv_error(201), bad_data=olv_error(202);

static uint32_t object(Cpu* c, uint32_t size, bool modify=false) {
    auto p=arg(c,0);
    if ((p&3) || !(modify ? output(p,size) : cafe_sync::mapped(p,size))) return 0;
    return p;
}

static uint32_t clear_record(Cpu* c) {
    const auto p=object(c,0x12000,true);
    if (p) {
        // Preserve the reserved bytes and the payloads behind the cleared flags.
        for (auto off : {0,4,8,0x10c,0x310,0x714,0x10744}) st32(p+off,0);
    }
    return p;
}

static uint32_t field(Cpu* c, unsigned size, unsigned offset, uint32_t limit=UINT32_MAX) {
    const auto p=object(c,size,true), value=arg(c,1);
    if (!p) return invalid;
    if (value>limit) return parameter;
    st32(p+offset,value);
    return ok;
}

static uint32_t set_text(Cpu* c, uint32_t off, uint32_t capacity) {
    const auto p=object(c,0x1000,true), src=arg(c,1);
    if (!p || (src&1)) return invalid;
    unsigned n=0;
    if (src) {
        for (;n<capacity;++n) {
            if (!cafe_sync::mapped(src,2*(n+1))) return invalid;
            if (!ld16(src+2*n)) break;
        }
        if (n==capacity) return small;
        if (n) std::memmove(mem::ptr(p+off),mem::ptr(src),n*2);
    }
    std::memset(mem::ptr(p+off+2*n),0,(capacity-n)*2);
    return ok;
}

static uint32_t set_blob(Cpu* c, bool icon) {
    const auto p=object(c,0x1000,true), src=arg(c,1), size=arg(c,2);
    if (!p) return invalid;
    if (src) {
        if (icon ? (size<0x10012 || size>0x1002c) : (!size || size>1024)) return small;
        if (!cafe_sync::mapped(src,size)) return invalid;
        // TGA stores the two 16-bit dimensions in little-endian order.
        if (icon && (ld32(src+12)!=0x80008000u || ld8(src+16)!=32)) return bad_data;
    }
    const auto slot=p+(icon?0x90c:0x904);
    st32(slot,src);
    st32(slot+4,src?size:0);
    return ok;
}

static uint32_t list_id(Cpu* c, bool indexed) {
    const auto p=object(c,0x1000,true), id=arg(c,1), index=arg(c,2);
    if (!p) return invalid;
    if (id==UINT32_MAX || (indexed && index>=20)) return parameter;
    unsigned needed=0;
    if (indexed) {
        st32(p+12+index*4,id);
        for (unsigned i=0;i<20;++i) needed+=ld32(p+12+4*i)!=0xfffffffeu;
    } else {
        st32(p+4,id);
        needed=(id!=0);
    }
    if (needed>ld32(p+8)) st32(p+8,needed);
    return ok;
}

static uint32_t set_post_id(Cpu* c) {
    const auto p=object(c,0x1000,true), src=arg(c,1), index=arg(c,2);
    if (!p || !src) return invalid;
    if (index>=20) return parameter;
    const auto dest=p+0x630+32*index;
    for (unsigned n=0;n<=22;++n) {
        if (!cafe_sync::mapped(src,n+1)) return invalid;
        if (!ld8(src+n)) {
            if (n) std::memmove(mem::ptr(dest),mem::ptr(src),n);
            std::memset(mem::ptr(dest+n),0,32-n);
            return ok;
        }
    }
    return parameter;
}
}  // namespace cafe_olv

HLE(nn_olv, __ct__Q3_2nn3olv21UploadedCommunityDataFv) { ret(c,cafe_olv::clear_record(c)); }
HLE(nn_olv, __ct__Q3_2nn3olv31UploadedFavoriteToCommunityDataFv) { ret(c,cafe_olv::clear_record(c)); }
HLE(nn_olv, __ct__Q3_2nn3olv24UploadCommunityDataParamFv) {
    const auto p=cafe_olv::object(c,0x1000,true);
    if (p) {
        st32(p,0);
        std::memset(mem::ptr(p+8),0,0x914-8);
    }
    ret(c,p);
}
HLE(nn_olv, __ct__Q3_2nn3olv34UploadFavoriteToCommunityDataParamFv) {
    const auto p=cafe_olv::object(c,0x40,true);
    if (p) { st32(p,0); st32(p+4,0); }
    ret(c,p);
}
HLE(nn_olv, SetFlags__Q3_2nn3olv24UploadCommunityDataParamFUi) { ret(c,cafe_olv::field(c,0x1000,0)); }
HLE(nn_olv, SetFlags__Q3_2nn3olv34UploadFavoriteToCommunityDataParamFUi) { ret(c,cafe_olv::field(c,0x40,0)); }
HLE(nn_olv, SetCommunityId__Q3_2nn3olv24UploadCommunityDataParamFUi) { ret(c,cafe_olv::field(c,0x1000,16,UINT32_MAX-1)); }
HLE(nn_olv, SetCommunityId__Q3_2nn3olv34UploadFavoriteToCommunityDataParamFUi) { ret(c,cafe_olv::field(c,0x40,4,UINT32_MAX-1)); }
HLE(nn_olv, SetTitleText__Q3_2nn3olv24UploadCommunityDataParamFPCw) { ret(c,cafe_olv::set_text(c,0x14,128)); }
HLE(nn_olv, SetDescriptionText__Q3_2nn3olv24UploadCommunityDataParamFPCw) { ret(c,cafe_olv::set_text(c,0x114,256)); }
HLE(nn_olv, SetAppData__Q3_2nn3olv24UploadCommunityDataParamFPCUcUi) { ret(c,cafe_olv::set_blob(c,false)); }
HLE(nn_olv, SetIconData__Q3_2nn3olv24UploadCommunityDataParamFPCUcUi) { ret(c,cafe_olv::set_blob(c,true)); }
HLE(nn_olv, SetCommunityId__Q3_2nn3olv30DownloadCommunityDataListParamFUi) { ret(c,cafe_olv::list_id(c,false)); }
HLE(nn_olv, SetCommunityId__Q3_2nn3olv30DownloadCommunityDataListParamFUiUc) { ret(c,cafe_olv::list_id(c,true)); }
HLE(nn_olv, SetFlags__Q3_2nn3olv15InitializeParamFUi) { ret(c,cafe_olv::field(c,0x40,0)); }
HLE(nn_olv, SetReportTypes__Q3_2nn3olv15InitializeParamFUi) { ret(c,cafe_olv::field(c,0x40,4)); }
HLE(nn_olv, SetSysArgs__Q3_2nn3olv15InitializeParamFPCvUi) {
    const auto p=cafe_olv::object(c,0x40,true), src=arg(c,1), n=arg(c,2);
    if (!p || !src || !cafe_sync::mapped(src,n)) return ret(c,cafe_olv::invalid);
    if (!n) return ret(c,cafe_olv::parameter);
    st32(p+16,src);
    st32(p+20,n);
    ret(c,cafe_olv::ok);
}
HLE(nn_olv, SetBodyTextMaxLength__Q3_2nn3olv25DownloadPostDataListParamFUi) { ret(c,cafe_olv::field(c,0x1000,0x8c0,255)); }
HLE(nn_olv, SetSearchPid__Q3_2nn3olv25DownloadPostDataListParamFUi) {
    const auto p=cafe_olv::object(c,0x1000,true);
    if (!p) return ret(c,cafe_olv::invalid);
    if (ld32(p)&7) return ret(c,cafe_olv::parameter);
    st32(p+8,arg(c,1));
    ret(c,cafe_olv::ok);
}
HLE(nn_olv, SetPostDate__Q3_2nn3olv25DownloadPostDataListParamFL) {
    const auto p=cafe_olv::object(c,0x1000,true);
    if (!p) return ret(c,cafe_olv::invalid);
    st64(p+0x8b0,arg64(c,5));  // PPC aligns the 64-bit date at r5:r6 after this.
    ret(c,cafe_olv::ok);
}
HLE(nn_olv, SetPostId__Q3_2nn3olv25DownloadPostDataListParamFPCcUi) { ret(c,cafe_olv::set_post_id(c)); }

namespace cafe_olv {
static uint32_t downloaded(Cpu* c, uint32_t offset) {
    auto p=object(c,0xc008);
    if (!p) return 0;
    return offset==0x34 ? ld32(p+offset) : ld8(p+offset);
}

static uint32_t topic_at(Cpu* c) {
    const auto list=object(c,0xc1000), index=arg(c,1);
    // Each entry includes a fixed array of 300 guest post pointers.
    return list && index<10 ? list+8+index*0x134b8 : 0;
}

static uint32_t title_text(Cpu* c) {
    const auto p=object(c,0x13000), dst=arg(c,1), cap=arg(c,2);
    if (!p) return invalid;
    if (!(ld32(p)&2)) return kMissingData;
    if (!dst || (dst&1) || cap>0x10000 || !output(dst,cap*2)) return invalid;
    auto src=p+0x1008;
    unsigned n=0;
    while (n<128 && n<cap && ld16(src+n*2)) ++n;
    if (n) std::memmove(mem::ptr(dst),mem::ptr(src),n*2);
    if (n<cap) std::memset(mem::ptr(dst+2*n),0,2*(cap-n));
    return ok;
}

// Binary fields in UploadedDataBase. Optional size and tag outputs are
// validated before moving any bytes, even if the caller reuses the record.
enum class Payload { App, Memo, Common };
static uint32_t get_payload(Cpu* c, Payload type) {
    const bool common=type==Payload::Common, memo=type==Payload::Memo;
    const auto p=object(c,common?0xc008:0xc208);
    if (!p) return invalid;
    if (!common && !(ld32(p)&(memo?2:4))) return kMissingData;
    const auto length=ld32(p+(common?0xa638:memo?0xa228:0xa62c));
    if (common && !length) return kMissingData;
    if (length>(common?0x1000u:memo?0xa000u:1024u)) return bad_data;
    const auto tag=common?arg(c,1):0u, dst=arg(c,1+common);
    const auto written=arg(c,2+common), cap=arg(c,3+common);
    if (!dst || (written && !writable_count(written)) || (tag && !writable_count(tag))) return invalid;
    if (!cap) return small;
    const auto n=length>cap?cap:length;
    if (!output(dst,n)) return invalid;
    const auto value=tag?ld32(p+0xa634):0u;
    if (n) std::memmove(mem::ptr(dst),mem::ptr(p+(common?0xa63c:memo?0x228:0xa22c)),n);
    if (tag) st32(tag,value);
    if (written) st32(written,n);
    return ok;
}

static uint32_t body_text(Cpu* c) {
    const auto p=object(c,0xc208), dst=arg(c,1), cap=arg(c,2);
    if (!p) return invalid;
    if (!(ld32(p)&1)) return kMissingData;
    if (!dst || (dst&1)) return invalid;
    if (!cap) return small;
    auto length=ld32(p+0x224);
    if (length>256) return bad_data;
    auto n=length>cap?cap:length;
    if (!output(dst,2*(n+(n<cap)))) return invalid;
    if (n) std::memmove(mem::ptr(dst),mem::ptr(p+0x24),2*n);
    if (n<cap) st16(dst+2*n,0);
    return ok;
}
}  // namespace cafe_olv

HLE(nn_olv, GetCountryId__Q3_2nn3olv18DownloadedDataBaseCFv) { ret(c,cafe_olv::downloaded(c,0x3a)); }
HLE(nn_olv, GetLanguageId__Q3_2nn3olv18DownloadedDataBaseCFv) { ret(c,cafe_olv::downloaded(c,0x39)); }
HLE(nn_olv, GetPlatformId__Q3_2nn3olv18DownloadedDataBaseCFv) { ret(c,cafe_olv::downloaded(c,0x38)); }
HLE(nn_olv, GetRegionId__Q3_2nn3olv18DownloadedDataBaseCFv) { ret(c,cafe_olv::downloaded(c,0x34)); }
HLE(nn_olv, GetCommunityId__Q3_2nn3olv18DownloadedPostDataCFv) {
    const auto p=cafe_olv::object(c,0xc208);
    ret(c,p?ld32(p+0xc008):0);
}
HLE(nn_olv, GetCommunityId__Q3_2nn3olv19DownloadedTopicDataCFv) {
    const auto p=cafe_olv::object(c,0x1000);
    ret(c,p?ld32(p+4):0);
}
HLE(nn_olv, GetTitleId__Q4_2nn3olv6hidden24DownloadedSystemPostDataCFv) {
    const auto p=cafe_olv::object(c,0xc408);
    ret64(c,p?ld64(p+0xc208):0);
}
HLE(nn_olv, GetTitleId__Q4_2nn3olv6hidden25DownloadedSystemTopicDataCFv) {
    const auto p=cafe_olv::object(c,0x13000);
    ret64(c,p?ld64(p+0x1000):0);
}
HLE(nn_olv, GetTitleIdNum__Q4_2nn3olv6hidden25DownloadedSystemTopicDataCFv) {
    const auto p=cafe_olv::object(c,0x13000), n=p?ld32(p+0x11338):0u;
    ret(c,n<=32?n:0);
}
HLE(nn_olv, TestFlags__Q4_2nn3olv6hidden25DownloadedSystemTopicDataCFUi) {
    const auto p=cafe_olv::object(c,0x13000);
    ret(c,p && (ld32(p)&arg(c,1)));
}
HLE(nn_olv, GetTitleText__Q4_2nn3olv6hidden25DownloadedSystemTopicDataCFPwUi) { ret(c,cafe_olv::title_text(c)); }
HLE(nn_olv, GetDownloadedSystemTopicDataNum__Q4_2nn3olv6hidden29DownloadedSystemTopicDataListCFv) {
    const auto p=cafe_olv::object(c,0xc1000), n=p?ld32(p):0u;
    ret(c,n<=10?n:0);
}
HLE(nn_olv, GetDownloadedSystemTopicData__Q4_2nn3olv6hidden29DownloadedSystemTopicDataListCFi) {
    ret(c,cafe_olv::topic_at(c));
}
HLE(nn_olv, GetDownloadedSystemPostDataNum__Q4_2nn3olv6hidden29DownloadedSystemTopicDataListCFi) {
    const auto p=cafe_olv::topic_at(c), n=p?ld32(p+0x13000):0u;
    ret(c,n<=300?n:0);
}
HLE(nn_olv, GetDownloadedSystemPostData__Q4_2nn3olv6hidden29DownloadedSystemTopicDataListCFiT1) {
    const auto p=cafe_olv::topic_at(c), i=arg(c,2);
    const auto post=p && i<300 ? ld32(p+0x13004+i*4):0u;
    ret(c,!(post&3) && cafe_sync::mapped(post,0xc408)?post:0);
}
HLE(nn_olv, TestFlags__Q3_2nn3olv16UploadedPostDataCFUi) {
    const auto p=cafe_olv::object(c,0xc208);
    ret(c,p && (ld32(p)&arg(c,1)));
}
HLE(nn_olv, GetFeeling__Q3_2nn3olv16UploadedPostDataCFv) {
    const auto p=cafe_olv::object(c,0xc208);
    ret(c,p?uint32_t(int32_t(int8_t(ld8(p+0xa630)))):0);
}
HLE(nn_olv, GetPostId__Q3_2nn3olv16UploadedPostDataCFv) {
    const auto p=cafe_olv::object(c,0xc208);
    ret(c,p && std::memchr(mem::ptr(p+4),0,32)?p+4:0);
}
HLE(nn_olv, GetAppDataSize__Q3_2nn3olv16UploadedPostDataCFv) {
    const auto p=cafe_olv::object(c,0xc208), n=p && (ld32(p)&4)?ld32(p+0xa62c):0u;
    ret(c,n<=1024?n:0);
}
HLE(nn_olv, GetAppData__Q3_2nn3olv16UploadedPostDataCFPUcPUiUi) { ret(c,cafe_olv::get_payload(c,cafe_olv::Payload::App)); }
HLE(nn_olv, GetBodyMemo__Q3_2nn3olv16UploadedPostDataCFPUcPUiUi) { ret(c,cafe_olv::get_payload(c,cafe_olv::Payload::Memo)); }
HLE(nn_olv, GetCommonData__Q3_2nn3olv16UploadedDataBaseFPUiPUcT1Ui) { ret(c,cafe_olv::get_payload(c,cafe_olv::Payload::Common)); }
HLE(nn_olv, GetBodyText__Q3_2nn3olv16UploadedPostDataCFPwUi) { ret(c,cafe_olv::body_text(c)); }
