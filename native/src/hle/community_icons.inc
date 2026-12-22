// SPDX-License-Identifier: MPL-2.0
// Guest-supplied compressed icon fields, following Cemu's OLV community and
// system topic layouts. Decode in temporary memory so a failing stream cannot
// overwrite the destination or leave a partially decoded record behind.
#include <zlib.h>
#include <vector>

namespace cafe_olv {
static uint32_t icon(Cpu* c, bool topic) {
    constexpr uint32_t max_bytes=0x1002c;
    constexpr uint32_t decode_error=(5u<<29)|(17u<<20)|(2006u<<7);
    const auto p=object(c,topic?0x13000:0x12000), dst=arg(c,1);
    const auto written=arg(c,2), capacity=arg(c,3);
    if (!p) return invalid;
    if (topic && !(ld32(p)&4)) return kMissingData;
    if (!dst || (written && !writable_count(written))) return invalid;
    if (capacity<max_bytes) return small;
    if (!topic && !(ld32(p)&8)) return kMissingData;
    if (!output(dst,max_bytes) || (written && uint64_t(written)<uint64_t(dst)+max_bytes &&
        uint64_t(dst)<uint64_t(written)+4)) return invalid;
    const auto src=p+(topic?0x1208:0x718), packed=ld32(src+max_bytes);
    auto reject=[&]() {
        if (written) st32(written,0);
        return decode_error;
    };
    if (!packed || packed>max_bytes) return reject();
    std::vector<uint8_t> bytes(max_bytes);
    uLongf amount=max_bytes;
    if (uncompress(bytes.data(),&amount,mem::ptr(src),packed)!=Z_OK || !amount) return reject();
    // Community icons carry a 128x128, 32-bit TGA. TGA headers are little-endian.
    if (!topic && (amount<18 || bytes[12]!=128 || bytes[13] || bytes[14]!=128 ||
        bytes[15] || bytes[16]!=32)) return reject();
    std::memcpy(mem::ptr(dst),bytes.data(),amount);
    if (written) st32(written,uint32_t(amount));
    return ok;
}
}
HLE(nn_olv, GetIconData__Q3_2nn3olv21UploadedCommunityDataCFPUcPUiUi) { ret(c,cafe_olv::icon(c,false)); }
HLE(nn_olv, GetIconData__Q3_2nn3olv23DownloadedCommunityDataCFPUcPUiUi) { ret(c,cafe_olv::icon(c,false)); }
HLE(nn_olv, GetIconData__Q3_2nn3olv31UploadedFavoriteToCommunityDataCFPUcPUiUi) { ret(c,cafe_olv::icon(c,false)); }
HLE(nn_olv, GetTitleIconData__Q4_2nn3olv6hidden25DownloadedSystemTopicDataCFPUcPUiUi) { ret(c,cafe_olv::icon(c,true)); }
