// SPDX-License-Identifier: MPL-2.0
// Local application metadata and argument exchange. Layouts follow devkitPro
// WUT sysapp/{args,title}.h. The argument stream uses the trailing tags seen
// in Cemu's sysapp service. Nothing here opens another host application.
#include "coreinit_generic_range.inc"
#include <string>
#include <vector>
#include <cstring>
#include <mutex>

extern "C" const unsigned long long nexo_title_id;
extern "C" const unsigned nexo_region;
extern "C" void imp_coreinit___OSGetCopyDataPtr(Cpu*);
extern "C" void imp_coreinit___OSGetCopyDataSize(Cpu*);
extern "C" void imp_coreinit___OSClearCopyData(Cpu*);
namespace cafe_transfer { bool append_sysargs(const uint8_t*, uint32_t); }
uint32_t mem_default_alloc(uint32_t, int32_t);
void mem_default_free(uint32_t);

namespace cafe_sysapp {
constexpr int32_t invalid = -10000, oversized = -30000, full = -40000, pack_full = -48000;
constexpr uint32_t max_data = 0x200000, max_block = 0x400000 - 4;
static std::mutex guard;

uint32_t product_area() {
    if (nexo_region & 4) return 4;
    if (nexo_region & 2) return 2;
    if (nexo_region & 1) return 1;
    return (nexo_region & 0x70) ? 2 : 4;
}

uint64_t system_title(uint32_t id, uint32_t area) {
    // Product family codes in SYSTEM_APP_ID order. The electronic manual
    // is a data title and has a different category from system applications.
    constexpr uint32_t family[] = {0x40,0x47,0x48,0x49,0x4a,0x4b,0x4c,0x4d,0x4e,0x59,0x5a,0x62};
    if (id >= 12) return 0;
    const uint64_t kind = id == 9 ? 0x0005001b10000000ull : 0x0005001010000000ull;
    const uint32_t region = area == 1 ? 0 : (area == 4 || area == 8) ? 2 : 1;
    return kind | (family[id] << 12) | (region << 8);
}

int32_t process_id(uint64_t title) {
    if ((title >> 48) != 5 || ((title >> 28) & 15) != 1) return -1;
    const auto category = uint16_t(title >> 32);
    const auto family = uint16_t(title >> 12);
    if (category == 0x10 && family == 0x40) return 2;
    if (category == 0 || category == 2 || category == 0x10) return 15;
    if (category == 0x30 && (family >> 4 == 1 || family >> 4 == 2)) {
        constexpr int32_t applet[] = {5,6,8,3,10,11,9,4,12,7};
        if ((family & 15) < 10) return applet[family & 15];
    }
    return -1;
}

void request_menu() {
    // ProcUI dispatches save/exit callbacks on the next guest message pump.
    // Setting the flag here also covers a request made inside a callback.
    std::lock_guard lk(cafe_proc::guard);
    cafe_proc::closing = true;
}

struct Block { uint32_t address, size; };
struct Entry { std::string name; Block payload; };
Block current() {
    Cpu cpu{};
    imp_coreinit___OSGetCopyDataSize(&cpu);
    const uint32_t size = cpu.r[3];
    if (!size) return {};
    imp_coreinit___OSGetCopyDataPtr(&cpu);
    return {cpu.r[3], size};
}

bool valid_name(const std::string& value) {
    if (value.empty() || value.size() >= 64) return false;
    for (unsigned char ch : value)
        if (ch <= 32 || ch >= 127 || ch == '<' || ch == '>' || ch == '=') return false;
    return true;
}
bool read_name(uint32_t ptr, std::string& value) {
    for (unsigned i = 0; i < 64; ++i) {
        if (!cafe_sync::mapped(ptr, i + 1)) return false;
        const auto ch = ld8(ptr + i);
        if (!ch) return valid_name(value);
        value.push_back(char(ch));
    }
    return false;
}
std::string trailer(const std::string& name, uint32_t size) {
    if (!size && name != "sys:pack") return "<" + name + ">";
    return "<" + name + " size=" + std::to_string(size) + ">";
}
using Bytes = std::vector<uint8_t>;
int32_t serialize(const std::string& name, Block data, Bytes& bytes) {
    if (data.size > max_data) return oversized;
    if (data.size && !cafe_sync::mapped(data.address, data.size)) return invalid;
    const auto tag = trailer(name, data.size);
    bytes.resize(data.size + tag.size());
    if (data.size) std::memcpy(bytes.data(), mem::ptr(data.address), data.size);
    std::memcpy(bytes.data() + data.size, tag.data(), tag.size());
    return 0;
}
int32_t append(Bytes& bytes, bool pack) {
    std::lock_guard lk(guard);
    if (pack) {
        const auto tag = trailer("sys:pack", current().size + uint32_t(bytes.size()));
        bytes.insert(bytes.end(), tag.begin(), tag.end());
    }
    return cafe_transfer::append_sysargs(bytes.data(), uint32_t(bytes.size())) ? 0 : pack ? pack_full : full;
}

// Each payload precedes its tag, so read from the end. Parse all records
// before invoking any callback. Embedded '>' bytes are legal binary data.
bool parse(Block block, std::vector<Entry>& entries, bool unpack) {
    if (!block.size) return true;
    if (block.size > max_block || !cafe_sync::mapped(block.address, block.size)) return false;
    const auto* p = mem::ptr(block.address);
    uint32_t end = block.size, tags = 0;
    while (end) {
        if (++tags > 4096 || p[end - 1] != '>') return false;
        uint32_t start = end - 1;
        while (start && p[start] != '<' && end - start <= 96) --start;
        if (p[start] != '<' || end - start < 3 || end - start > 96) return false;
        const std::string tag(reinterpret_cast<const char*>(p + start + 1), end - start - 2);
        const auto split = tag.find(' ');
        const auto name = tag.substr(0, split);
        if (!valid_name(name)) return false;
        uint32_t len = 0;
        if (split != std::string::npos) {
            if (tag.compare(split, 6, " size=") || split + 6 == tag.size()) return false;
            for (auto i = split + 6; i < tag.size(); ++i) {
                if (tag[i] < '0' || tag[i] > '9') return false;
                len = len * 10 + unsigned(tag[i] - '0');
                if (len > start) return false;
            }
        }
        end = start - len;
        if (unpack && name == "sys:pack") {
            if (len != start) return false;
            end = start;
        } else entries.push_back({name, {block.address + end, len}});
    }
    return true;
}

int32_t deserialize(Cpu* c, Block block, uint32_t callback, uint32_t user) {
    std::vector<Entry> entries;
    if (!callback || !dispatch::lookup(callback) || !parse(block, entries, false)) return 1;
    if (entries.empty()) return 0;
    const auto record = mem_default_alloc(80, 16);
    if (!record) return 1;
    struct Scratch { uint32_t p; ~Scratch() { mem_default_free(p); } } scratch{record};
    if (!cafe_sync::mapped(record, 80)) return 1;
    for (const auto& entry : entries) {
        st32(record, record + 16);
        st32(record + 4, entry.payload.size);
        st32(record + 8, entry.payload.address);
        std::memcpy(mem::ptr(record + 16), entry.name.c_str(), entry.name.size() + 1);
        guest_call(c, callback, {record, user});
    }
    return 0;
}
bool standard(const Entry& entry, uint32_t out) {
    if (entry.name != "sys:anchor" && entry.name != "sys:result") return false;
    const uint32_t offset = entry.name == "sys:anchor" ? 0 : 8;
    st32(out + offset, entry.payload.address);
    st32(out + offset + 4, entry.payload.size);
    return true;
}
int32_t get_standard(uint32_t out) {
    if (!cafe_sync::mapped(out, 16)) return invalid;
    std::lock_guard lk(guard);
    std::vector<Entry> entries;
    if (!parse(current(), entries, true)) return 1;
    std::memset(mem::ptr(out), 0, 16);
    for (auto it = entries.rbegin(); it != entries.rend(); ++it) standard(*it, out);
    return 0;
}
// Cemu's SysAccountArgs18, sysSettingsArguments_t and sysMiiStudioArguments2_t
// use different output layouts from the launch requests in WUT. Only unpack
// the caller's own argument stream. No system app or profile is opened.
enum class Destination { Account, Settings, Studio };
int32_t unpack(uint32_t out, Destination dest) {
    const bool settings=dest==Destination::Settings, studio=dest==Destination::Studio;
    const uint32_t size=settings?0x1c:studio?0x20:0x18;
    if ((out&3) || !cafe_sync::mapped(out,size)) return invalid;
    std::lock_guard lk(guard);
    auto block=current();
    if (block.size && out<block.address+block.size && block.address<out+size) return invalid;
    std::vector<Entry> entries;
    if (!parse(block,entries,true)) return 1;
    uint32_t words[8]{};
    for (auto it=entries.rbegin();it!=entries.rend();++it) {
        auto name=it->name;
        if (settings) for (auto& ch:name) if (ch>='A' && ch<='Z') ch+='a'-'A';
        const auto [p,n]=it->payload;
        if (name=="sys:anchor" || name=="sys:result") {
            const auto offset=name=="sys:anchor"?0:2;
            words[offset]=p;
            words[offset+1]=n;
        } else if (settings && name=="needs_return") {
            words[5]=1;
        } else if (settings && (name=="jump_to" || name=="first_boot_kind")) {
            if (n!=4) return invalid;
            words[name=="jump_to"?4:6]=ld32(p);
        } else if (!settings && (name=="mode" || name=="slot_id")) {
            if (n!=4) return invalid;
            words[((name=="mode")==studio)?4:5]=ld32(p);
        } else if (studio && name=="mii") {
            if (n!=0x60) return invalid;
            words[6]=p;
            words[7]=n;
        }
    }
    // Nothing is published until every selected field has validated.
    for (uint32_t i=0;i<size/4;++i) st32(out+4*i,words[i]);
    return 0;
}
int32_t get_arguments(uint32_t args, uint32_t caller) {
    if (caller && !cafe_sync::mapped(caller, 16)) return invalid;
    std::lock_guard lk(guard);
    std::vector<Entry> entries;
    if (!parse(current(), entries, true)) return 1;
    unsigned count = 0;
    if (args) {
        for (;; ++count) {
            if (count >= 256 || !cafe_sync::mapped(args, count * 16 + 4)) return invalid;
            if (!ld32(args + count * 16)) break;
        }
    }
    for (unsigned i = 0; i < count; ++i) {
        const auto slot = args + i * 16;
        const auto id = ld32(slot);
        std::memset(mem::ptr(slot + 4), 0, 12);
        for (const auto& entry : entries) {
            if ((id == 100 && entry.name == "sys:anchor") || (id == 101 && entry.name == "sys:result")) {
                st32(slot + 4, 3); // SYS_ARG_TYPE_DATA
                st32(slot + 8, entry.payload.address);
                st32(slot + 12, entry.payload.size);
                break;
            }
        }
    }
    if (caller) {
        st32(caller, process_id(nexo_title_id));
        st32(caller + 4, 0);
        st64(caller + 8, nexo_title_id);
    }
    return 0;
}
} // namespace cafe_sysapp

HLE(sysapp, _SYSGetSystemApplicationTitleId) {
    ret64(c, cafe_sysapp::system_title(arg(c, 0), cafe_sysapp::product_area()));
}
HLE(sysapp, _SYSGetSystemApplicationTitleIdByProdArea) {
    ret64(c, cafe_sysapp::system_title(arg(c, 0), arg(c, 1)));
}
HLE(sysapp, SYSCheckTitleExists) { ret(c, nexo_title_id && arg64(c, 3) == nexo_title_id); }
HLE(sysapp, SYSGetCallerTitleId) { ret64(c, nexo_title_id); }
HLE(sysapp, SYSGetCallerUPID) { ret(c, cafe_sysapp::process_id(nexo_title_id)); }
HLE(sysapp, SYSGetCallerPFID) { ret(c, cafe_sysapp::process_id(nexo_title_id)); }
HLE(sysapp, SYSGetUPIDFromTitleID) { ret(c, cafe_sysapp::process_id(arg64(c, 3))); }
HLE(sysapp, SYSGetPFIDFromTitleID) { ret(c, cafe_sysapp::process_id(arg64(c, 3))); }
HLE(coreinit, OSGetUPID) { ret(c, cafe_sysapp::process_id(nexo_title_id)); }
HLE(coreinit, OSGetPFID) { ret(c, cafe_sysapp::process_id(nexo_title_id)); }
HLE(sysapp, SYSLaunchMenu) { cafe_sysapp::request_menu(); }
HLE(sysapp, _SYSLaunchMenuWithCheckingAccount) {
    const auto slot = arg(c, 0);
    if (slot == 1 || slot == 0xfe) cafe_sysapp::request_menu();
}
HLE(sysapp, SYSClearSysArgs) {
    std::lock_guard lk(cafe_sysapp::guard);
    imp_coreinit___OSClearCopyData(c);
}
HLE(sysapp, SYSPackArgs) {
    cafe_sysapp::Bytes bytes;
    ret(c, cafe_sysapp::append(bytes, true));
}
HLE(sysapp, SYSSerializeSysArgs) {
    using namespace cafe_sysapp;
    std::string name;
    Bytes bytes;
    if (!read_name(arg(c, 0), name)) { ret(c, invalid); return; }
    const auto status = serialize(name, {arg(c, 1), arg(c, 2)}, bytes);
    ret(c, status ? status : append(bytes, false));
}
HLE(sysapp, SYSSerializeSysArgsToBuffer) {
    using namespace cafe_sysapp;
    std::string name;
    Bytes bytes;
    const auto dst = arg(c, 0), written = arg(c, 1), capacity = arg(c, 2);
    if (!read_name(arg(c, 3), name) || !cafe_sync::mapped(written, 4)) { ret(c, invalid); return; }
    const auto status = serialize(name, {arg(c, 4), arg(c, 5)}, bytes);
    if (status) { ret(c, status); return; }
    const auto n = uint32_t(bytes.size());
    if (n > capacity) { ret(c, full); return; }
    if (!cafe_sync::mapped(dst, n)) { ret(c, invalid); return; }
    std::memcpy(mem::ptr(dst), bytes.data(), n);
    st32(written, n);
    ret(c, 0);
}
HLE(sysapp, SYSDeserializeSysArgsFromBlock) {
    ret(c, cafe_sysapp::deserialize(c, {arg(c, 0), arg(c, 1)}, arg(c, 2), arg(c, 3)));
}
HLE(sysapp, SYSDeserializeSysArgs) {
    ret(c, cafe_sysapp::deserialize(c, cafe_sysapp::current(), arg(c, 0), arg(c, 1)));
}
HLE(sysapp, _SYSSerializeStandardArgsIn) {
    using namespace cafe_sysapp;
    const auto p = arg(c, 0);
    if (!cafe_sync::mapped(p, 8)) { ret(c, invalid); return; }
    if (ld32(p + 4) > 0x1000) { ret(c, full); return; }
    Bytes bytes;
    const auto status = serialize("sys:anchor", {ld32(p), ld32(p + 4)}, bytes);
    ret(c, status ? status : append(bytes, true));
}
HLE(sysapp, _SYSDeserializeStandardArg) {
    using namespace cafe_sysapp;
    const auto p = arg(c, 0), out = arg(c, 1);
    std::string name;
    if (!cafe_sync::mapped(p, 12) || !cafe_sync::mapped(out, 16) || !read_name(ld32(p), name) ||
        (ld32(p + 4) && !cafe_sync::mapped(ld32(p + 8), ld32(p + 4)))) { ret(c, 0); return; }
    ret(c, standard({name, {ld32(p + 8), ld32(p + 4)}}, out));
}
HLE(sysapp, SYSGetStandardArgs) { ret(c, cafe_sysapp::get_standard(arg(c, 0))); }
HLE(sysapp, _SYSGetSettingsArgs) { ret(c,cafe_sysapp::unpack(arg(c,0),cafe_sysapp::Destination::Settings)); }
HLE(sysapp, _SYSGetAccountArgs) { ret(c,cafe_sysapp::unpack(arg(c,0),cafe_sysapp::Destination::Account)); }
HLE(sysapp, _SYSGetMiiStudioArgs) { ret(c,cafe_sysapp::unpack(arg(c,0),cafe_sysapp::Destination::Studio)); }
HLE(sysapp, SYSGetArguments) { ret(c, cafe_sysapp::get_arguments(arg(c, 0), arg(c, 1))); }
