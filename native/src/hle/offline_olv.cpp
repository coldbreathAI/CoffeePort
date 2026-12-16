// Additional Cafe nn_olv calls used even when Initialize reports unavailable.
// No account, downloaded content or portal session exists in the offline runtime.
#include <cstring>

#include "../runtime.h"
#include "coreinit_generic_range.inc"

namespace {
constexpr uint32_t kUnavailable = 0xA0000000u;  // same nn::Result as Initialize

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
}  // namespace

HLE(nn_olv, GetMiiNickname__Q3_2nn3olv18DownloadedDataBaseCFv) { ret(c, empty_text()); }
HLE(nn_olv, GetPostId__Q3_2nn3olv18DownloadedDataBaseCFv) { ret(c, empty_text()); }
HLE(nn_olv, GetTopicTag__Q3_2nn3olv18DownloadedDataBaseCFv) { ret(c, empty_text()); }
HLE(nn_olv, GetPostDate__Q3_2nn3olv18DownloadedDataBaseCFv) { ret64(c, 0); }
HLE(nn_olv, GetUserPid__Q3_2nn3olv18DownloadedDataBaseCFv) { ret(c, 0); }
HLE(nn_olv, TestFlags__Q3_2nn3olv18DownloadedDataBaseCFUi) { ret(c, 0); }
HLE(nn_olv, GetCommentCount__Q3_2nn3olv18DownloadedPostDataCFv) { ret(c, 0); }
HLE(nn_olv, GetEmpathyCount__Q3_2nn3olv18DownloadedPostDataCFv) { ret(c, 0); }
HLE(nn_olv, GetExternalImageDataSize__Q3_2nn3olv18DownloadedDataBaseCFv) { ret(c, 0); }

HLE(nn_olv, DownloadExternalImageData__Q3_2nn3olv18DownloadedDataBaseCFPvPUiUi) {
    // r3 = this, r4 = image buffer, r5 = bytes written, r6 = capacity.
    // A failed download leaves the caller's image and object untouched.
    const uint32_t written = arg(c, 2);
    if (writable_count(written)) st32(written, 0);
    ret(c, kUnavailable);
}

#ifdef NEXO_GENERIC
HLE(nn_olv, GetExternalBinaryDataSize__Q3_2nn3olv18DownloadedDataBaseCFv) { ret(c,0); }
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
