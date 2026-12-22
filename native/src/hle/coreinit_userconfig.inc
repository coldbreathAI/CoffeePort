// SPDX-License-Identifier: MPL-2.0
// Guest-only UserConfig. Layout, types and errors follow WUT userconfig.h.
// Each request fits a single 4 KiB Cafe UC message, including its 8-byte
// header. Values remain in this title process. No host files or settings.
#include "coreinit_generic_range.inc"
#include <array>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace cafe_uc {
enum class Command : uint32_t { Read = 0x30, Write = 0x31, Delete = 0x32 };
constexpr int32_t invalid = -0x200005, bad_type = -0x200006, non_leaf = -0x200008;
constexpr int32_t missing = -0x200009, too_long = -0x20000b, different_roots = -0x20000c;
constexpr int32_t bad_location = -0x20000d, no_buffers = -0x200022;
constexpr uint32_t stride = 0x54, max_bytes = 4096, max_items = (max_bytes - 8) / stride;
constexpr uint32_t async_size = 0x1c;
struct Value {
    uint32_t type;
    std::vector<uint8_t> bytes;
};
struct Item {
    std::string name;
    uint32_t type, capacity, address;
};
static std::mutex guard;
static std::unordered_set<uint32_t> handles;
static uint32_t next_handle = 0;
using Store = std::unordered_map<std::string, Value>;

static Value word(uint32_t n) {
    return {3, {uint8_t(n >> 24), uint8_t(n >> 16), uint8_t(n >> 8), uint8_t(n)}};
}
static Store& settings() {
#ifdef NEXO_GENERIC
    const auto country = local_settings().country;
#else
    const auto country = 105u;
#endif
    static Store values = {
        {"cafe.language", word(console_language())},
        {"cafe.cntry_reg", word(country)},
        {"cafe.eula_agree", {1, {1}}},
        {"cafe.initial_launch", {1, {2}}},
        {"cafe.version", {2, {0, 0}}},
        {"cafe.eco", {1, {0}}},
        {"cafe.fast_boot", {1, {0}}},
        {"cafe.eula_version", word(0)},
        {"parent.enable", {1, {0}}},
        {"p_acct1.net_communication_on_game", {1, {0}}},
        {"p_acct1.int_movie", {1, {0}}},
        {"p_acct1.int_browser", {1, {0}}},
        {"p_acct1.network_launcher", {1, {0}}},
    };
    return values;
}
static bool overlaps(uint32_t a, uint32_t n, uint32_t b, uint32_t m) {
    return uint64_t(a) < uint64_t(b) + m && uint64_t(b) < uint64_t(a) + n;
}
static int32_t key(uint32_t entry, std::string& name, std::string& root) {
    const auto* begin = reinterpret_cast<const char*>(mem::ptr(entry));
    const auto* end = static_cast<const char*>(std::memchr(begin, 0, 64));
    if (!end) return too_long;
    name.assign(begin, end);
    if (name.starts_with("sys:")) {
        name.erase(0, 4);
        if (name.find(':') != std::string::npos) return bad_location;
    }
    const auto prefix = name.find(':');
    if (prefix != std::string::npos && !name.starts_with("slc:") && !name.starts_with("ram:"))
        return bad_location;
    const auto start = prefix == std::string::npos ? 0 : prefix + 1;
    if (start >= name.size() || name[start] == '.' || name.back() == '.' ||
        name.find("..") != std::string::npos ||
        name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-", start)
            != std::string::npos) return invalid;
    auto first = name.substr(0, name.find('.'));
    if (!root.empty() && root != first) return different_roots;
    root = std::move(first);
    return 0;
}
static int32_t apply(Store& store, Command op, const Item& item) {
    auto found = store.find(item.name);
    if (op == Command::Delete) {
        if (found == store.end()) return missing;
        store.erase(found);
        return 0;
    }
    const auto type = item.type;
    if (type == 8) return non_leaf;
    if (type < 1 || type > 7) return bad_type;
    // Some clients use UC unsigned byte for parent.enable, others use a
    // word. Serialize the same switch at the requested width in guest byte
    // order. Do not silently coerce arbitrary user-defined fields.
    if (item.name == "parent.enable") {
        if (type != 1 && type != 3) return bad_type;
        const auto width = type == 1 ? 1u : 4u;
        if (item.capacity < width) return invalid;
        if (op == Command::Read) {
            if (found == store.end()) return missing;
            if (found->second.type != 1 || found->second.bytes.size() != 1) return bad_type;
            std::memset(mem::ptr(item.address), 0, width);
            st8(item.address + width - 1, found->second.bytes.front());
        } else {
            const auto v = width == 1 ? ld8(item.address) : ld32(item.address);
            if (v > 1) return invalid;
            if (found == store.end() && store.size() >= 512) return no_buffers;
            store.insert_or_assign(item.name, Value{1, {uint8_t(v)}});
        }
        return 0;
    }
    if (found != store.end() && found->second.type != type) return bad_type;
    const uint32_t size = type == 1 ? 1 : type == 2 ? 2 : type <= 5 ? 4 : item.capacity;
    if (item.capacity < size) return invalid;
    auto* data = mem::ptr(item.address);
    if (op == Command::Read) {
        if (found == store.end()) return missing;
        const auto& bytes = found->second.bytes;
        if (bytes.size() > item.capacity) return type == 6 ? too_long : invalid;
        std::memcpy(data, bytes.data(), bytes.size());
        if (type >= 6 && bytes.size() < item.capacity)
            std::memset(data + bytes.size(), 0, item.capacity - bytes.size());
        return 0;
    }
    if (found == store.end() && store.size() >= 512) return no_buffers;
    uint32_t length = size;
    if (type == 6) {
        const auto* end = static_cast<const uint8_t*>(std::memchr(data, 0, size));
        if (!end) return too_long;
        length = uint32_t(end - data) + 1;
    }
    store.insert_or_assign(item.name, Value{type, std::vector<uint8_t>(data, data + length)});
    return 0;
}
static int32_t run(Cpu* c, Command op, bool asynchronous = false) {
    const uint32_t handle = arg(c, 0), count = arg(c, 1), items = arg(c, 2);
    const uint32_t async = asynchronous ? arg(c, 3) : 0;
    if (count > max_items) return no_buffers;
    if (!count || !cafe_sync::mapped(items, count * stride)) return invalid;
    uint32_t callback = 0, context = 0;
    if (async) {
        if (!cafe_sync::mapped(async, async_size) || overlaps(items, count * stride, async, async_size))
            return invalid;
        callback = ld32(async);
        context = ld32(async + 4);
        const auto sp = c->r[1];
        if (!callback || !dispatch::lookup(callback) || (sp & 3) || sp < mem::kMem2Start + 64 ||
            !cafe_sync::mapped(sp - 64, 64)) return invalid;
    }
    // Snapshot and validate every descriptor before any buffer is written.
    std::array<Item, max_items> rows{};
    std::string root;
    for (uint32_t i = 0; i < count; ++i) {
        const auto p = items + stride * i;
        auto& row = rows[i];
        if (auto error = key(p, row.name, root)) return error;
        row.type = ld32(p + 0x44);
        row.capacity = ld32(p + 0x4c);
        row.address = ld32(p + 0x50);
        if (row.capacity > max_bytes) return no_buffers;
        if (op == Command::Delete) continue;
        if (!row.capacity || !cafe_sync::mapped(row.address, row.capacity) ||
            overlaps(row.address, row.capacity, items, count * stride) ||
            (async && overlaps(row.address, row.capacity, async, async_size))) return invalid;
    }
    int32_t result = 0;
    {
        std::lock_guard lk(guard);
        if (!handles.contains(handle)) return invalid;
        auto& store = settings();
        for (uint32_t i = 0; i < count; ++i) {
            const auto error = apply(store, op, rows[i]);
            st32(items + i * stride + 0x48, error);
            if (error) result = error;
        }
    }
    if (!async) return result;
    // In-memory requests complete inline. A callback can read, write or close
    // the same handle. It observes final errors and never runs under our lock.
    st32(async + 8, uint32_t(op));
    st32(async + 12, 0);
    st32(async + 16, count);
    st32(async + 20, items);
    st32(async + 24, 0);
    guest_call(c, callback, {uint32_t(result), uint32_t(op), count, items, context});
    return 0;
}
} // namespace cafe_uc

HLE(coreinit, UCOpen) {
    std::lock_guard lk(cafe_uc::guard);
    if (cafe_uc::handles.size() >= 64) { ret(c, cafe_uc::no_buffers); return; }
    do {
        cafe_uc::next_handle = (cafe_uc::next_handle % 0x7fffffffu) + 1;
    } while (cafe_uc::handles.contains(cafe_uc::next_handle));
    cafe_uc::handles.insert(cafe_uc::next_handle);
    ret(c, cafe_uc::next_handle);
}
HLE(coreinit, UCClose) {
    std::lock_guard lk(cafe_uc::guard);
    ret(c, cafe_uc::handles.erase(arg(c, 0)) ? 0 : cafe_uc::invalid);
}
HLE(coreinit, UCReadSysConfig) { ret(c, cafe_uc::run(c, cafe_uc::Command::Read)); }
HLE(coreinit, UCWriteSysConfig) { ret(c, cafe_uc::run(c, cafe_uc::Command::Write)); }
HLE(coreinit, UCDeleteSysConfig) { ret(c, cafe_uc::run(c, cafe_uc::Command::Delete)); }
HLE(coreinit, UCReadSysConfigAsync) { ret(c, cafe_uc::run(c, cafe_uc::Command::Read, true)); }
HLE(coreinit, UCWriteSysConfigAsync) { ret(c, cafe_uc::run(c, cafe_uc::Command::Write, true)); }
HLE(coreinit, UCDeleteSysConfigAsync) { ret(c, cafe_uc::run(c, cafe_uc::Command::Delete, true)); }
