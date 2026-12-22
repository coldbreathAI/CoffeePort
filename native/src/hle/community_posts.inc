// SPDX-License-Identifier: MPL-2.0
// Value fields of downloaded and uploaded records from the public Decaf
// nn_olv structures. No portal session, network or host data is involved.
namespace cafe_olv {
static uint32_t downloaded_record(Cpu* c,unsigned size) {
    auto p=object(c,size,true);
    if (!p) return 0;
    // Keep the guest virtual table. Direct HLE calls do not fabricate one.
    std::memset(mem::ptr(p),0,0xc000);
    std::memset(mem::ptr(p+0xc004),0,size-0xc004);
    return p;
}
static uint32_t uploaded_record(Cpu* c) {
    auto p=object(c,0xc208,true);
    if (!p) return 0;
    for (unsigned off:{0u,0x224u,0xa228u,0xa62cu,0xa634u,0xa638u})
        st32(p+off,0);
    st8(p+4,0); st8(p+0xa630,0);
    return p;
}
static uint32_t topic_record(Cpu* c,unsigned size) {
    auto p=object(c,size,true);
    if (p) std::memset(mem::ptr(p),0,size);
    return p;
}
}
HLE(nn_olv, __ct__Q3_2nn3olv18DownloadedDataBaseFv) { ret(c,cafe_olv::downloaded_record(c,0xc008)); }
HLE(nn_olv, __ct__Q3_2nn3olv16UploadedPostDataFv) { ret(c,cafe_olv::uploaded_record(c)); }
HLE(nn_olv, __ct__Q4_2nn3olv6hidden24DownloadedSystemPostDataFv) { ret(c,cafe_olv::downloaded_record(c,0xc408)); }
HLE(nn_olv, __ct__Q4_2nn3olv6hidden25DownloadedSystemTopicDataFv) { ret(c,cafe_olv::topic_record(c,0x13000)); }
HLE(nn_olv, __ct__Q4_2nn3olv6hidden29DownloadedSystemTopicDataListFv) { ret(c,cafe_olv::topic_record(c,0xc1000)); }
HLE(nn_olv, GetTitleId__Q4_2nn3olv6hidden25DownloadedSystemTopicDataCFUi) {
    auto p=cafe_olv::object(c,0x13000), i=arg(c,1);
    const auto n=p?ld32(p+0x11338):0u;
    ret64(c,n<=32 && i<n?ld64(p+0x11238+i*8):0);
}
HLE(nn_olv, GetExternalUrl__Q3_2nn3olv18DownloadedDataBaseCFv) {
    auto p=cafe_olv::object(c,0xc008);
    ret(c,p && (ld32(p)&32) && std::memchr(mem::ptr(p+0xa980),0,256)?p+0xa980:0);
}
