// SPDX-License-Identifier: MPL-2.0
// Local single-player environment. No outbound traffic or host settings writes.
#include "../runtime.h"
#include "../automatic.h"
#include "guest_menu.h"
#include "coreinit_generic_range.inc"
#include <atomic>
#include <array>
#include <mutex>
#include <cstring>
#include <cstdio>

extern "C" void imp_coreinit_OSGetTime(Cpu*);
extern "C" void imp_coreinit_OSTicksToCalendarTime(Cpu*);
namespace {
constexpr uint32_t unavailable = 0xA0000000u;
constexpr uint32_t failed = 0xffffffffu;
constexpr uint32_t local_persistent_id = 0x80000001u; // /vol/save/80000001
constexpr uint32_t aoc_not_initialized = uint32_t(-2);
constexpr uint32_t aoc_already_initialized = uint32_t(-3);
constexpr uint32_t aoc_not_found = uint32_t(-16);
std::atomic<bool> aoc_ready{};
std::atomic<bool> friends_ready{}, foreground_exit{};
std::atomic<uint32_t> mem1_storage{}, bucket_storage{};
thread_local uint32_t socket_error{};
void no_socket(Cpu *c, uint32_t result=failed) {
    socket_error=38; // SO_ENETDOWN
    ret(c,result);
}
bool writable_buffer(uint32_t address, uint32_t size) {
    return cafe_sync::mapped(address,size) &&
           ((address>=mem::kMem2Start && address<mem::kRuntimeEnd) ||
            address>=mem::kFgBucket);
}
void reply_word(Cpu *c, uint32_t word, uint32_t result=0) {
    if((arg(c,0)&3) || !writable_buffer(arg(c,0),4)) {ret(c,unavailable);return;}
    st32(arg(c,0),word);
    ret(c,result);
}
uint32_t aoc_capacity(uint32_t titles) { return titles>256 ? 256 : titles; }
uint32_t aoc_work_bytes(uint32_t titles) { return 0x80 + 0x61*aoc_capacity(titles); }
bool valid_aoc_work(uint32_t work, uint32_t size, uint32_t titles) {
    const uint32_t needed=aoc_work_bytes(titles);
    return size>=needed && writable_buffer(work,needed);
}
bool read_ipv4(uint32_t p, uint32_t& result) {
    uint32_t ip=0;
    for(unsigned i=0;i<4;i++){
        unsigned octet=0,n=0;
        for(;;){
            if(!cafe_sync::mapped(p,1)) return false;
            const auto ch=ld8(p++);
            if(ch<'0' || ch>'9'){
                if(!n || ch!=(i==3?0:'.')) return false;
                break;
            }
            octet=octet*10+(ch-'0');
            if(++n>3 || octet>255) return false;
        }
        ip=(ip<<8)|octet;
    }
    result=ip;
    return true;
}
bool parse_ipv4(uint32_t p, uint32_t out) {
    uint32_t ip;
    if (!writable_buffer(out,4) || !read_ipv4(p,ip)) return false;
    st32(out,ip);
    return true;
}
}
HLE(coreinit,MCP_Open) { ret(c,1); }
HLE(coreinit,MCP_Close) { ret(c,arg(c,0)==1?0:failed); }
HLE(coreinit,MCP_GetSysProdSettings) {
    const auto dst=arg(c,1);
    if(!writable_buffer(dst,0x46) || arg(c,0)!=1) {ret(c,failed);return;}
#ifdef __SWITCH__
    unsigned mask=nexo_region;
#else
    unsigned mask=4;
#endif
    // Select one supported product area, not the multi-region title mask.
    mask &= 0x77;
    if(!mask) mask=4;
    unsigned area=(mask&4)?4:(mask&2)?2:(mask&1)?1:(mask&-mask);
    std::memset(mem::ptr(dst),0,0x46);
    st32(dst,area); st32(dst+8,area);
    mem::write_cstr(dst+0x10,area==4?"PAL":"NTSC",5);
    ret(c,0);
}
HLE(coreinit,OSEnableForegroundExit) { foreground_exit=true;ret(c,0); }
HLE(coreinit,OSReleaseForeground) {
    mem1_storage = bucket_storage = 0;
    ret(c,0);
}
// A single foreground process owns the bucket for its entire lifetime. Track
// the optional backup reservation without touching guest data on registration.
HLE(proc_ui, ProcUISetBucketStorage) {
    const auto p=arg(c,0), size=arg(c,1);
    if (!p) bucket_storage=0;
    else if (size && p>=mem::kMem2Start && uint64_t(p)+size<=mem::kMem2End)
        bucket_storage=p;
}
HLE(proc_ui,ProcUISetMEM1Storage) { mem1_storage=arg(c,0);ret(c,0); }
HLE(nn_acp,ACPGetNetworkTime) {
    auto out=arg(c,0), accurate=arg(c,1);
    if (!out) {ret(c,failed);return;}
    imp_coreinit_OSGetTime(c);
    st64(out,arg64(c,3));
    if(accurate) st32(accurate,0);
    ret(c,0);
}
HLE(nn_acp,ACPConvertNetworkTimeToOSCalendarTime) {
    if(!arg(c,2)){ret(c,failed);return;}
    imp_coreinit_OSTicksToCalendarTime(c);ret(c,0);
}
namespace {
bool local_slot(uint8_t slot) { return slot == 1 || slot == 0xfe; }
}
#ifdef NEXO_GENERIC
#include "guest_preferences.inc"
#include "offline_adapters.inc"
#include "video_session.inc"
#include "power_session.inc"
#include "annex_b.inc"
#include "controller_session.inc"
#include "usb_session.inc"
#include "absent_devices.inc"
#include "net_session.inc"
#include "smd_pool.inc"
#include "smd_ipc.inc"
#include "local_radio.inc"
#include "radio_bindings.inc"
#include "reader_session.inc"
#include "reader_bindings.inc"
#include "local_bindings.inc"
#include "title_catalog.inc"
#include "session_feedback.inc"
#include "system_unavailable.inc"
#include "foreground_only.inc"
namespace {
// A reproducible local player. FFLStoreData is a 96-byte interchange record,
// not a guest-native struct. Its name uses little-endian UTF-16. The ACT
// screen-name API instead writes 11 big-endian code units including the NUL.
constexpr char player[] = "Player";
static_assert(sizeof(player) <= 11);

uint32_t write_player_name(uint32_t out, bool valid) {
    if ((out & 1) || !writable_buffer(out, 22)) return unavailable;
    std::memset(mem::ptr(out), 0, 22);
    if (!valid) return unavailable;
    for (unsigned i = 0; i + 1 < sizeof(player); ++i) st16(out + i * 2, player[i]);
    return 0;
}

uint32_t write_local_avatar(uint32_t out, bool valid) {
    if (!writable_buffer(out, 96)) return unavailable;
    auto* data = reinterpret_cast<uint8_t*>(mem::ptr(out));
    std::memset(data, 0, 96);
    if (!valid) return unavailable;
    data[0] = 3;     // record version
    data[3] = 0x30;  // birth platform
    data[4] = 1;     // local transferable ID
    data[12] = 0xd0; // ordinary Wii U profile, private local identifier
    data[15] = data[16] = data[21] = 1;
    data[25] = 5u << 2;
    for (unsigned i = 0; i + 1 < sizeof(player); ++i) data[0x1a + i * 2] = player[i];
    data[0x2e] = data[0x2f] = 64;
    data[0x30] = 1; // local only
    data[0x32] = 7;
    data[0x33] = 1;
    auto field = [&](unsigned offset, uint16_t value) {
        data[offset] = uint8_t(value);
        data[offset + 1] = uint8_t(value >> 8);
    };
    // Neutral features, specified in the packed record's field order.
    field(0x34, 2 | (4 << 9) | (3 << 13)); // eyes
    field(0x36, 4 | (2 << 5) | (12 << 9));
    field(0x38, 6 | (1 << 5) | (4 << 8) | (3 << 12)); // eyebrows
    field(0x3a, 6 | (2 << 5) | (9 << 9));
    field(0x3c, (4 << 5) | (9 << 9)); // nose
    field(0x3e, 1 | (4 << 9) | (3 << 13)); // mouth
    data[0x40] = 13;
    field(0x42, (4 << 6) | (10 << 10));
    field(0x44, (4 << 7) | (10 << 11));
    field(0x46, (4 << 1) | (2 << 5) | (20 << 10));
    // CRC-16/XMODEM, stored high byte first.
    uint16_t crc = 0;
    for (unsigned i = 0; i < 94; ++i) {
        crc ^= uint16_t(data[i]) << 8;
        for (int bit = 0; bit < 8; ++bit)
            crc = uint16_t((crc << 1) ^ ((crc & 0x8000) ? 0x1021 : 0));
    }
    data[94] = uint8_t(crc >> 8);
    data[95] = uint8_t(crc);
    return 0;
}
} // namespace

HLE(nn_act,GetMii__Q2_2nn3actFP12FFLStoreData) { ret(c,write_local_avatar(arg(c,0),true)); }
HLE(nn_act,GetMiiEx__Q2_2nn3actFP12FFLStoreDataUc) {
    ret(c, write_local_avatar(arg(c,0), local_slot(uint8_t(arg(c,1)))));
}
HLE(nn_act,GetMiiName__Q2_2nn3actFPw) { ret(c,write_player_name(arg(c,0),true)); }
HLE(nn_act,GetMiiNameEx__Q2_2nn3actFPwUc) {
    ret(c, write_player_name(arg(c,0), local_slot(uint8_t(arg(c,1)))));
}
#endif

HLE(nn_act,GetTransferableId__Q2_2nn3actFUi) { ret64(c,1); }
HLE(nn_act,GetPersistentId__Q2_2nn3actFv) { ret(c,local_persistent_id); }
HLE(nn_act,GetPersistentIdEx__Q2_2nn3actFUc) {
    const uint8_t slot = uint8_t(arg(c,0));
    ret(c, slot == 1 || slot == 0xFE ? local_persistent_id : 0u);
}
HLE(coreinit,OSGetShutdownReason) { ret(c,0); } // Normal launch, no shutdown requested.
HLE(coreinit,OSGetCoreCount) { ret(c,3); }
#include "profile_services.inc"
#ifdef NEXO_GENERIC
#include "background_records.inc"
#endif
HLE(nn_act,IsNetworkAccount__Q2_2nn3actFv) { ret(c,0); }
HLE(nn_act,HasNfsAccount__Q2_2nn3actFv) { ret(c,0); }
HLE(nn_act,AcquireNexServiceToken__Q2_2nn3actFP26ACTNexAuthenticationResultUi) { ret(c,unavailable); }
HLE(nn_act,Cancel__Q2_2nn3actFv) { ret(c,0); }
HLE(nn_act,GetErrorCode__Q2_2nn3actFRCQ2_2nn6Result) { ret(c,arg(c,0)&&ld32(arg(c,0))?1100:0); }
#ifndef NEXO_GENERIC
HLE(nn_ac,ConnectAsync__Q2_2nn2acFv) { ret(c,unavailable); }
#endif
HLE(nn_ac,GetAssignedAddress__Q2_2nn2acFPUl) { reply_word(c,0,unavailable); }
HLE(nn_ac,GetAssignedSubnet__Q2_2nn2acFPUl) { reply_word(c,0,unavailable); }
// The query succeeds, but the connection failed. Status 0 means connected.
HLE(nn_ac,GetConnectStatus__Q2_2nn2acFPQ3_2nn2ac6Status) { reply_word(c,failed); }
HLE(nn_ac,GetConnectResult__Q2_2nn2acFPQ2_2nn6Result) { reply_word(c,unavailable); }


// The local runtime has no installed add-on titles. Enumerating an empty
// catalog is supported. Opening a title cannot return a mount path.
HLE(nn_aoc,AOC_CalculateWorkBufferSize) { ret(c,aoc_work_bytes(arg(c,0))); }
HLE(nn_aoc,AOC_Initialize) { ret(c,aoc_ready.exchange(true)?aoc_already_initialized:0); }
HLE(nn_aoc,AOC_Finalize) { ret(c,aoc_ready.exchange(false)?0:aoc_not_initialized); }
HLE(nn_aoc,AOC_ListTitle) {
    const uint32_t count=arg(c,0), titles=arg(c,1), capacity=aoc_capacity(arg(c,2));
    if((count&3) || !writable_buffer(count,4)){ret(c,failed);return;}
    st32(count,0);
    if(!aoc_ready){ret(c,aoc_not_initialized);return;}
    if((capacity && !writable_buffer(titles,0x68*capacity)) ||
       !valid_aoc_work(arg(c,3),arg(c,4),capacity)){ret(c,failed);return;}
    ret(c,0);
}
HLE(nn_aoc,AOC_OpenTitle) {
    if(!aoc_ready){ret(c,aoc_not_initialized);return;}
    if(!writable_buffer(arg(c,0),1) || !cafe_sync::mapped(arg(c,1),0x68) ||
       !valid_aoc_work(arg(c,2),arg(c,3),0)){ret(c,failed);return;}
    ret(c,aoc_not_found);
}
#ifdef NEXO_GENERIC
#include "friend_session.inc"
HLE(nn_fp,Initialize__Q2_2nn2fpFv) { ret(c,cafe_friends::initialize(true)); }
HLE(nn_fp,Finalize__Q2_2nn2fpFv) { ret(c,cafe_friends::initialize(false)); }
#else
HLE(nn_fp,Initialize__Q2_2nn2fpFv) { friends_ready=true;ret(c,0); }
HLE(nn_fp,Finalize__Q2_2nn2fpFv) { friends_ready=false;ret(c,0); }
#endif
HLE(nn_fp,IsInitialized__Q2_2nn2fpFv) { ret(c,friends_ready.load()); }
#ifdef NEXO_GENERIC
namespace {
void empty_friend_list(Cpu* c) {
    // r3 is the optional PID array, r4 the number of entries written.
    const uint32_t count = arg(c,1);
    if ((count & 3) || !writable_buffer(count,4)) { ret(c,unavailable); return; }
    st32(count,0);
    ret(c,friends_ready && (!arg(c,3) || writable_buffer(arg(c,0),4)) ? 0 : unavailable);
}
}
HLE(nn_fp,GetFriendList__Q2_2nn2fpFPUiT1UiT3) { empty_friend_list(c); }
HLE(nn_fp,GetFriendListAll__Q2_2nn2fpFPUiT1UiT3) { empty_friend_list(c); }
HLE(nn_fp,GetFriendAccountId__Q2_2nn2fpFPA17_cPCUiUi) {
    // There are no principals to resolve. A zero-length query is valid and
    // writes nothing. Never manufacture IDs for unknown principals.
    ret(c,friends_ready && !arg(c,2) ? 0 : unavailable);
}
HLE(nn_fp,GetMyAccountId__Q2_2nn2fpFPc) {
    if (writable_buffer(arg(c,0),1)) st8(arg(c,0),0);
    ret(c,unavailable);
}
HLE(nn_fp,GetMyPrincipalId__Q2_2nn2fpFv) { ret(c,0); }
HLE(nn_fp,GetMyMii__Q2_2nn2fpFP12FFLStoreData) {
    ret(c,write_local_avatar(arg(c,0),friends_ready.load()));
}
HLE(nn_fp,GetMyScreenName__Q2_2nn2fpFPw) {
    ret(c,write_player_name(arg(c,0),friends_ready.load()));
}
HLE(nn_fp,HasLoggedIn__Q2_2nn2fpFv) { ret(c,0); }
HLE(nn_fp,IsOnline__Q2_2nn2fpFv) { ret(c,0); }
HLE(nn_fp,Logout__Q2_2nn2fpFv) { ret(c,friends_ready ? 0 : unavailable); }
#include "friend_operations.inc"
#include "friend_offline.inc"
HLE(nn_fp,LoginAsync__Q2_2nn2fpFPFQ2_2nn6ResultPv_vPv) { cafe_friends::submit(c,0); }
HLE(nn_fp,RegisterAccountAsync__Q2_2nn2fpFPFQ2_2nn6ResultPv_vPv) { cafe_friends::submit(c,0); }
HLE(nn_fp,UpdateGameModeDescription__Q2_2nn2fpFPCw) { ret(c,cafe_friends::updateMode(c,false,true)); }
#else
HLE(nn_fp,RegisterAccountAsync__Q2_2nn2fpFPFQ2_2nn6ResultPv_vPv) { ret(c,unavailable); }
HLE(nn_fp,UpdateGameModeDescription__Q2_2nn2fpFPCw) { ret(c,unavailable); }
#endif
HLE(nn_fp,ResultToErrorCode__Q2_2nn2fpFQ2_2nn6Result) {
    auto p=arg(c,0);
    ret(c, cafe_sync::mapped(p,4) && !ld32(p) ? 0 : 1100);
}
#include "local_daemons.inc"

#ifdef NEXO_GENERIC
namespace {
// No input device is connected to this backend. Never grant a live handle
// or report recorded samples, and never retain the guest's sample buffer.
constexpr uint32_t mic_disconnected = uint32_t(-8);
constexpr uint32_t mic_invalid_handle = uint32_t(-2);
void clear_mic_output(uint32_t address, uint32_t bytes) {
    if (!(address & 3) && writable_buffer(address,bytes)) std::memset(mem::ptr(address),0,bytes);
}
}
HLE(mic,MICInit) {
    const uint32_t error = arg(c,3);
    if (!(error & 3) && writable_buffer(error,4)) st32(error,mic_disconnected);
    ret(c,failed); // handle -1, separate from the error in *r6
}
HLE(mic,MICGetStatus) {
    clear_mic_output(arg(c,1),12); // state, available samples, read position
    ret(c,mic_invalid_handle);
}
HLE(mic,MICGetState) {
    clear_mic_output(arg(c,2),4);
    ret(c,mic_invalid_handle);
}
HLE(mic,MICOpen) { ret(c,mic_invalid_handle); }
HLE(mic,MICClose) { ret(c,mic_invalid_handle); }
HLE(mic,MICSetState) { ret(c,mic_invalid_handle); }
HLE(mic,MICSetDataConsumed) { ret(c,mic_invalid_handle); }
HLE(mic,MICUninit) { ret(c,mic_invalid_handle); }

#include "guest_resolver.inc"
#ifdef NEXO_GENERIC
#include "local_profile_api.inc"
#include "offline_transport.inc"
#include "socket_pool.inc"
#include "keyboard_queue.inc"
#endif
HLE(nsysnet,set_resolver_allocator) {
    const uint32_t alloc = arg(c,0), release = arg(c,1);
    if ((alloc || release) && (!alloc || !release || ((alloc | release) & 3) ||
        !dispatch::lookup(alloc) || !dispatch::lookup(release))) {
        ret(c,failed);
        return;
    }
    std::lock_guard hold(cafe_resolver::guard);
    cafe_resolver::allocator=alloc;
    cafe_resolver::deallocator=release;
    ret(c,0);
}
#endif

// Both guest memory and network byte order are big-endian.
HLE(nsysnet,htonl) { ret(c,arg(c,0)); }
HLE(nsysnet,ntohl) { ret(c,arg(c,0)); }
HLE(nsysnet,htons) { ret(c,arg(c,0)&0xffff); }
HLE(nsysnet,ntohs) { ret(c,arg(c,0)&0xffff); }
HLE(nsysnet,inet_aton) { ret(c,parse_ipv4(arg(c,0),arg(c,1))); }
HLE(nsysnet,inet_pton) {
    if(arg(c,0)!=2 || !arg(c,1) || !arg(c,2)){ret(c,failed);return;}
    ret(c,parse_ipv4(arg(c,1),arg(c,2)));
}
HLE(nsysnet,inet_ntoa) {
    // guest in_addr is passed in a register as one big-endian word
    static thread_local const auto text=mem::runtime_alloc(16,4);
    auto ip=arg(c,0);
    char address[16];
    std::snprintf(address,sizeof(address),"%u.%u.%u.%u",ip>>24,(ip>>16)&255,(ip>>8)&255,ip&255);
    mem::write_cstr(text,address,16);
    ret(c,text);
}
#ifndef NEXO_GENERIC
HLE(nsysnet,gethostbyname) { no_socket(c,0); }
#endif
HLE(nsysnet,socketlasterr) { ret(c,socket_error); }
#define OFFLINE_NET(fn) HLE(nsysnet,fn) { no_socket(c); }
OFFLINE_NET(socket)
OFFLINE_NET(bind)
OFFLINE_NET(connect)
OFFLINE_NET(listen)
OFFLINE_NET(accept)
OFFLINE_NET(getsockname)
OFFLINE_NET(getsockopt)
OFFLINE_NET(recv)
OFFLINE_NET(recvfrom)
OFFLINE_NET(select)
OFFLINE_NET(send)
OFFLINE_NET(sendto)
OFFLINE_NET(setsockopt)
OFFLINE_NET(shutdown)
OFFLINE_NET(socketclose)
#ifndef NEXO_GENERIC
OFFLINE_NET(NSSLCreateContext)
OFFLINE_NET(NSSLAddServerPKIGroups)
OFFLINE_NET(NSSLDestroyContext)
#endif
#undef OFFLINE_NET

// No guest network handle is issued. Fail operations with a documented error,
// clear the result counters even on failure and accept cleanup of a null handle.
#define CURL_LOCAL(fn,status) HLE(nlibcurl,curl_##fn) { ret(c,status); }
CURL_LOCAL(easy_init,0)
CURL_LOCAL(multi_init,0)
CURL_LOCAL(share_init,0)
CURL_LOCAL(easy_cleanup,0)
CURL_LOCAL(easy_reset,0)
CURL_LOCAL(easy_pause,2)
CURL_LOCAL(easy_getinfo,2)
CURL_LOCAL(easy_setopt,2)
HLE(nlibcurl,curl_easy_strerror) {
    static const auto msg=[](){
        auto ptr=mem::runtime_alloc(32,4);
        mem::write_cstr(ptr,"Network unavailable",32);return ptr;
    }();
    ret(c,msg);
}
CURL_LOCAL(formfree,0)
CURL_LOCAL(multi_cleanup,1)
CURL_LOCAL(multi_add_handle,1)
CURL_LOCAL(multi_remove_handle,1)
CURL_LOCAL(share_cleanup,3)
CURL_LOCAL(share_setopt,3)
CURL_LOCAL(slist_append,0)
CURL_LOCAL(slist_free_all,0)
#undef CURL_LOCAL
HLE(nlibcurl,curl_multi_fdset) { if(arg(c,4))st32(arg(c,4),failed);ret(c,1); }
HLE(nlibcurl,curl_multi_timeout) { if(arg(c,1))st32(arg(c,1),failed);ret(c,1); }
HLE(nlibcurl,curl_multi_info_read) { if(arg(c,1))st32(arg(c,1),0);ret(c,0); }
HLE(nlibcurl,curl_multi_perform) { if(arg(c,1))st32(arg(c,1),0);ret(c,1); }
