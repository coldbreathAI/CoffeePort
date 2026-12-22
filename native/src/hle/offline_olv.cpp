// Additional Cafe nn_olv calls used even when Initialize reports unavailable.
// No account, downloaded content or portal session exists in the offline runtime.
#include <cstring>

#include "../runtime.h"
#include "coreinit_generic_range.inc"

namespace {
constexpr uint32_t kUnavailable = 0xA0000000u;  // same nn::Result as Initialize
#ifdef NEXO_GENERIC
// Cafe nn::Result: level 6, nn_olv module 17, description in units of 128.
constexpr uint32_t olv_error(uint32_t code) {
    return (6u << 29) | (17u << 20) | (code << 7);
}
constexpr uint32_t kNotInitialized = olv_error(205);
constexpr uint32_t kMissingData = olv_error(208);
#endif

// These fields return borrowed pointers. Both char and UTF-16 readers need
// a valid guest address, including callers that copy a whole fixed-size field.
uint32_t empty_text() {
    static const uint32_t address = [] {
        constexpr uint32_t bytes = 256;
        const uint32_t a = mem::runtime_alloc(bytes, 16);
        std::memset(mem::ptr(a), 0, bytes);
        return a;
    }();
    return address;
}

bool writable_count(uint32_t address) {
    return (address & 3u) == 0 && cafe_sync::mapped(address, 4) &&
           ((address >= mem::kMem2Start && address < mem::kRuntimeEnd) ||
            address >= mem::kFgBucket);
}
uint32_t downloaded_post(Cpu* c, unsigned size=0xc008) {
    const auto p=arg(c,0);
    return !(p&3) && cafe_sync::mapped(p,size)?p:0;
}
uint32_t downloaded_post_id(Cpu* c) {
    const auto p=downloaded_post(c);
    return p && std::memchr(mem::ptr(p+8),0,32)?p+8:empty_text();
}
uint32_t available_size(Cpu* c, unsigned flag, unsigned offset) {
    auto p=downloaded_post(c);
    return p && (ld32(p)&flag)?ld32(p+offset):0;
}
}  // namespace

HLE(nn_olv, GetMiiNickname__Q3_2nn3olv18DownloadedDataBaseCFv) { ret(c, empty_text()); }
HLE(nn_olv, GetPostId__Q3_2nn3olv18DownloadedDataBaseCFv) { ret(c,downloaded_post_id(c)); }
HLE(nn_olv, GetTopicTag__Q3_2nn3olv18DownloadedDataBaseCFv) {
    auto p=downloaded_post(c);
    if (p) for (unsigned i=0;i<304;i+=2)
        if (!ld16(p+0xa244+i)) { ret(c,p+0xa244); return; }
    ret(c,empty_text());
}
HLE(nn_olv, GetPostDate__Q3_2nn3olv18DownloadedDataBaseCFv) {
    auto p=downloaded_post(c); ret64(c,p?ld64(p+0x28):0);
}
HLE(nn_olv, GetUserPid__Q3_2nn3olv18DownloadedDataBaseCFv) { ret(c, 0); }
HLE(nn_olv, TestFlags__Q3_2nn3olv18DownloadedDataBaseCFUi) {
    auto p=downloaded_post(c); ret(c,p && (ld32(p)&arg(c,1)));
}
HLE(nn_olv, GetCommentCount__Q3_2nn3olv18DownloadedPostDataCFv) {
    auto p=downloaded_post(c,0xc208); ret(c,p?ld32(p+0xc010):0);
}
HLE(nn_olv, GetEmpathyCount__Q3_2nn3olv18DownloadedPostDataCFv) {
    auto p=downloaded_post(c,0xc208); ret(c,p?ld32(p+0xc00c):0);
}
HLE(nn_olv, GetExternalImageDataSize__Q3_2nn3olv18DownloadedDataBaseCFv) { ret(c,available_size(c,4,0xa97c)); }

HLE(nn_olv, DownloadExternalImageData__Q3_2nn3olv18DownloadedDataBaseCFPvPUiUi) {
    // r3 = this, r4 = image buffer, r5 = bytes written, r6 = capacity.
    // A failed download leaves the caller's image and object untouched.
    const uint32_t written = arg(c, 2);
    if (writable_count(written)) st32(written, 0);
    ret(c, kUnavailable);
}

#ifdef NEXO_GENERIC
HLE(nn_olv, GetAppDataSize__Q3_2nn3olv18DownloadedDataBaseCFv) {
    auto n=available_size(c,64,0xa774); ret(c,n<=1024?n:0);
}
HLE(nn_olv, GetPostId__Q3_2nn3olv18DownloadedPostDataCFv) { ret(c,downloaded_post_id(c)); }
HLE(nn_olv, GetMiiData__Q3_2nn3olv18DownloadedDataBaseCFP12FFLStoreData) {
    // The data flag is always clear. Leave the 96-byte FFLStoreData intact.
    ret(c, kMissingData);
}

// Initialize never creates a session. Reject parameter changes before reading
// any UTF-16 strings, stamp payloads or caller-owned work buffers.
HLE(nn_olv, SetSearchKey__Q3_2nn3olv19UploadPostDataParamFPCwUc) { ret(c, kNotInitialized); }
HLE(nn_olv, SetSearchKey__Q3_2nn3olv25DownloadPostDataListParamFPCw) { ret(c, kNotInitialized); }
HLE(nn_olv, SetTopicTag__Q3_2nn3olv19UploadPostDataParamFPCw) { ret(c, kNotInitialized); }
HLE(nn_olv, AddStampData__Q3_2nn3olv28UploadPostDataByPostAppParamFPCUcUi) { ret(c, kNotInitialized); }
HLE(nn_olv, SetWork__Q3_2nn3olv28UploadPostDataByPostAppParamFPUcUi) { ret(c, kNotInitialized); }
HLE(nn_olv, __dt__Q3_2nn3olv28UploadPostDataByPostAppParamFv) {
    // The offline constructor allocates nothing and SetWork takes no ownership.
    ret(c, 0);
}

HLE(nn_olv, GetExternalBinaryDataSize__Q3_2nn3olv18DownloadedDataBaseCFv) { ret(c,available_size(c,8,0xa878)); }
HLE(nn_olv, DownloadExternalBinaryData__Q3_2nn3olv18DownloadedDataBaseCFPvPUiUi) {
    const uint32_t written = arg(c,2);
    if (writable_count(written)) st32(written,0);
    ret(c,kUnavailable);
}
HLE(nn_olv, SetExternalBinaryData__Q3_2nn3olv15UploadParamBaseFPCUcUi) { ret(c,kUnavailable); }
HLE(nn_olv, SetFlags__Q3_2nn3olv19UploadPostDataParamFUi) { ret(c,kUnavailable); }
#endif

// Constructors return this. We never retain pointers or copy user-provided
// strings, images or account information into host storage.
HLE(nn_olv, __ct__Q3_2nn3olv19StartPortalAppParamFv) { ret(c, arg(c, 0)); }
HLE(nn_olv, __ct__Q3_2nn3olv28UploadEmpathyToPostDataParamFv) { ret(c, arg(c, 0)); }
HLE(nn_olv, __ct__Q3_2nn3olv19UploadPostDataParamFv) { ret(c, arg(c, 0)); }
HLE(nn_olv, __ct__Q3_2nn3olv28UploadDirectMessageDataParamFv) { ret(c, arg(c, 0)); }
HLE(nn_olv, SetPostId__Q3_2nn3olv19StartPortalAppParamFPCc) { ret(c, kUnavailable); }
HLE(nn_olv, SetUserPid__Q3_2nn3olv19StartPortalAppParamFUi) { ret(c, kUnavailable); }
HLE(nn_olv, SetPostId__Q3_2nn3olv28UploadEmpathyToPostDataParamFPCc) { ret(c, kUnavailable); }
HLE(nn_olv, SetExternalImageData__Q3_2nn3olv15UploadParamBaseFPCUcUi) { ret(c, kUnavailable); }
HLE(nn_olv, SetFeeling__Q3_2nn3olv15UploadParamBaseFQ3_2nn3olv7Feeling) { ret(c, kUnavailable); }
HLE(nn_olv, SetFlags__Q3_2nn3olv28UploadPostDataByPostAppParamFUi) { ret(c, kUnavailable); }
HLE(nn_olv, StartPortalApp__Q2_2nn3olvFPCQ3_2nn3olv19StartPortalAppParam) { ret(c, kUnavailable); }
HLE(nn_olv, UploadEmpathyToPostData__Q2_2nn3olvFPCQ3_2nn3olv28UploadEmpathyToPostDataParam) {
    ret(c, kUnavailable);
}
HLE(nn_olv, UploadDirectMessageData__Q2_2nn3olvFPCQ3_2nn3olv28UploadDirectMessageDataParam) {
    ret(c, kUnavailable);
}
HLE(nn_olv, UploadPostData__Q2_2nn3olvFPCQ3_2nn3olv19UploadPostDataParam) {
    ret(c, kUnavailable);
}

#ifdef NEXO_GENERIC
#include "community_records.inc"
#include "community_parameters.inc"
#include "community_posts.inc"
#if defined(__SWITCH__) || defined(NEXO_OLV_ICONS)
#include "community_icons.inc"
#endif
#include "quick_start.inc"
#endif
